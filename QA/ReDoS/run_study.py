#!/usr/bin/env python3
"""Time icgrep and three other engines on the ReDoS examples.

For each pattern of redos-examples.json, the attack of attacks.json
(prefix + pump * k + suffix, on one line) is written at sizes of 64 bytes
to 16 MiB (256 MiB for icgrep), growing by 4, and each engine counts the matching lines of each
file:

  icgrep   the Parabix grep (wall time; also its time on an empty file)
  python   Python's re.search (time of the search alone, in a child process)
  pcre2    GNU grep -P (PCRE2, with its backtracking limits)
  ripgrep  ripgrep's default engine, Rust's regex crate (automaton based)

An engine stops at the first size that takes more than STOP seconds or that
does not finish in TIMEOUT seconds.  The growth of each engine's time is the
exponent b in t ~ n^b, between the last two sizes whose time (less the
engine's empty-file time) is above FLOOR.

    python3 run_study.py --icgrep ../../build/bin/icgrep [-o results.json]
        [--engines icgrep,python,pcre2,ripgrep] [--only R001,R002] [--max-size 24]

The results go to results.json (every time) and results.tsv (one line per
pattern); report.py turns them into tables.
"""

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time

STOP = 2.0      # seconds: no larger size once a run takes this long
TIMEOUT = 10.0  # seconds: a run is killed after this long
FLOOR = 0.02    # seconds above the empty-file time for a point to count in the growth

ENV = dict(os.environ, LC_ALL="C.UTF-8")

PY_SEARCH = r"""
import re, sys, time, warnings
warnings.simplefilter("ignore")
pat = open(sys.argv[1], encoding="utf-8").read()
line = open(sys.argv[2], encoding="utf-8").read().rstrip("\n")
rx = re.compile(pat)
t0 = time.perf_counter()
m = rx.search(line)
print(time.perf_counter() - t0, 1 if m else 0)
"""


def build(attack, n):
    p, u, s = attack["prefix"], attack["pump"], attack["suffix"]
    k = max(1, (n - len(p.encode()) - len(s.encode())) // max(1, len(u.encode())))
    return p + u * k + s


def message(text):
    """The first lines of an error message, on one line."""
    lines = [ln.strip() for ln in text.splitlines() if ln.strip()][:4]
    return " ".join(lines)[:300]


def run_cmd(cmd, timeout=TIMEOUT):
    t0 = time.perf_counter()
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=timeout, env=ENV)
    except subprocess.TimeoutExpired:
        return {"time": None, "status": "timeout"}
    dt = time.perf_counter() - t0
    out = r.stdout.decode("utf-8", "replace").strip()
    err = r.stderr.decode("utf-8", "replace").strip()
    if r.returncode == 1 and not out and not err:
        out = "0"   # ripgrep prints nothing when no line matches
    if r.returncode not in (0, 1) or (err and not out):
        return {"time": dt, "status": "error", "error": message(err or out) or f"exit {r.returncode}"}
    try:
        count = int(out.splitlines()[-1])
    except (ValueError, IndexError):
        return {"time": dt, "status": "error", "error": (out or err)[:200]}
    res = {"time": dt, "status": "ok", "count": count}
    if err:
        res["stderr"] = err.splitlines()[0][:200]
    return res


class Engine:
    name = "?"
    repeat_below = 0.5  # repeat runs shorter than this, and keep the fastest

    def __init__(self, args, patfile):
        self.args = args
        self.patfile = patfile

    def measure(self, pattern, path):
        best = None
        for _ in range(3):
            r = self.once(pattern, path)
            if best is None or (r["time"] is not None and best["time"] is not None
                                and r["time"] < best["time"]):
                best = r
            if r["status"] != "ok" or r["time"] is None or r["time"] >= self.repeat_below:
                break
        return best


class Icgrep(Engine):
    name = "icgrep"

    def once(self, pattern, path):
        return run_cmd([self.args.icgrep, *self.args.icgrep_arg, "-c", "-f", self.patfile, path])


class Pcre2(Engine):
    name = "pcre2"

    def once(self, pattern, path):
        return run_cmd([self.args.gnu_grep, "-c", "-P", "-f", self.patfile, path])


class Ripgrep(Engine):
    name = "ripgrep"

    def once(self, pattern, path):
        return run_cmd([self.args.rg, "-c", "--no-config", "-f", self.patfile, path])


class Python(Engine):
    name = "python"

    def once(self, pattern, path):
        t0 = time.perf_counter()
        try:
            r = subprocess.run([sys.executable, "-I", "-c", PY_SEARCH, self.patfile, path],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            return {"time": None, "status": "timeout"}
        if r.returncode != 0:
            err = r.stderr.decode("utf-8", "replace").strip().splitlines()
            return {"time": time.perf_counter() - t0, "status": "error",
                    "error": err[-1][:200] if err else f"exit {r.returncode}"}
        t, c = r.stdout.decode().split()
        return {"time": float(t), "status": "ok", "count": int(c)}


ENGINES = {"icgrep": Icgrep, "python": Python, "pcre2": Pcre2, "ripgrep": Ripgrep}


def growth(points, base):
    """Exponent b of t ~ n^b between the last two points above the floor."""
    good = [(n, t - base) for n, t in points if t is not None and t - base >= FLOOR]
    if len(good) < 2:
        return None
    (n1, t1), (n2, t2) = good[-2], good[-1]
    if t1 <= 0 or t2 <= 0:
        return None
    return round(math.log(t2 / t1) / math.log(n2 / n1), 2)


def classify(res):
    """A word for how an engine's time grows on the attack."""
    if res.get("unsupported"):
        return "rejected"
    pts = res["points"]
    if not pts:
        return "error"
    last = pts[-1]
    if last["status"] == "error":
        err = last.get("error", "")
        what = "gave up (limit)" if ("limit" in err or "exceeded" in err) else "error"
        return what if len(pts) == 1 else f"{what} at {last['size']}"
    b = res.get("growth")
    timed_out = last["status"] == "timeout"
    if (timed_out or last["time"] >= STOP) and last["size"] <= 256:
        return "exponential"
    if timed_out and (b is None or b < 1.4):
        return "super-linear"   # finished one size, timed out at four times that
    if b is None:
        return "linear (below floor)"
    if b < 1.4:
        return "linear"
    if b < 2.5:
        return "quadratic"
    if b < 4.5:
        return "cubic+"
    return "exponential"


def slow_at(res):
    """The smallest size that took STOP seconds or more, or timed out."""
    for p in res.get("points", []):
        if p["status"] == "timeout" or (p["status"] == "ok" and p["time"] >= STOP):
            return p["size"]
    return None


RECHECK = ("icgrep", "ripgrep")


def run_ladder(eng, pattern, ladder, infile):
    points = []
    for n in ladder:
        r = eng.measure(pattern, infile(n))
        r["size"] = n
        if r["time"] is not None:
            r["time"] = round(r["time"], 4)
        points.append(r)
        if r["status"] != "ok" or r["time"] is None or r["time"] >= STOP:
            break
    return points


def linear(points, base):
    if not points or points[-1]["status"] != "ok" or points[-1]["time"] >= STOP:
        return False
    b = growth([(p["size"], p["time"]) for p in points], base)
    return b is None or b < 1.4


def merge_points(a, b):
    by = {p["size"]: p for p in a}
    for p in b:
        q = by.get(p["size"])
        if q is None or (p["time"] is not None and (q["time"] is None or p["time"] < q["time"])):
            by[p["size"]] = p
    out = []
    for n in sorted(by):
        out.append(by[n])
        p = by[n]
        if p["status"] != "ok" or p["time"] is None or p["time"] >= STOP:
            break
    return out


def study(entry, attack, engines, args, tmp):
    pattern = entry["pattern"]
    patfile = os.path.join(tmp, "pattern.txt")
    with open(patfile, "w", encoding="utf-8") as f:
        f.write(pattern + "\n")
    # the Python child reads the file whole; keep the newline out of the pattern
    pyfile = os.path.join(tmp, "pattern.py.txt")
    with open(pyfile, "w", encoding="utf-8") as f:
        f.write(pattern)
    sizes = [4 ** k for k in range(3, args.max_size // 2 + 1)]
    out = {"id": entry["id"], "pattern": pattern, "role": entry["role"],
           "attack": attack["attack"], "engines": {}}
    empty = os.path.join(tmp, "empty.txt")
    open(empty, "w").close()
    files = {}

    def infile(n):
        if n not in files:
            path = os.path.join(tmp, f"in{n}.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(build(attack["attack"], n) + "\n")
            os.sync()   # no write-back of a large file while it is being timed
            files[n] = path
        return files[n]

    for name in engines:
        eng = ENGINES[name](args, pyfile if name == "python" else patfile)
        res = {"points": []}
        if name == "python" and attack.get("python", "ok") != "ok":
            res["unsupported"] = attack["python"]
            res["class"] = "rejected"
            out["engines"][name] = res
            continue
        e0 = eng.measure(pattern, empty)   # also warms icgrep's object cache
        e0 = eng.measure(pattern, empty)
        if e0["status"] == "error":
            res["unsupported"] = e0.get("error", "error")
            res["class"] = "rejected"
            out["engines"][name] = res
            continue
        base = e0["time"] if name != "python" else 0.0
        res["empty_time"] = round(e0["time"], 4) if e0["time"] is not None else None
        top = args.icgrep_max_size if name == "icgrep" else args.max_size
        ladder = [4 ** k for k in range(max(3, args.min_size // 2), top // 2 + 1)]
        res["points"] = run_ladder(eng, pattern, ladder, infile)
        if name in RECHECK and not linear(res["points"], base):
            # automaton engines should be linear: time the ladder once more and keep
            # the faster time at each size, so that a stall of the machine is not
            # taken for super-linear growth
            again = run_ladder(eng, pattern, ladder, infile)
            res["points"] = merge_points(res["points"], again)
            res["rechecked"] = True
        res["growth"] = growth([(p["size"], p["time"]) for p in res["points"]], base)
        res["class"] = classify(res)
        res["slow_at"] = slow_at(res)
        oks = [p for p in res["points"] if p["status"] == "ok"]
        if oks:
            res["largest_ok"] = {"size": oks[-1]["size"], "time": oks[-1]["time"],
                                 "count": oks[-1].get("count")}
        out["engines"][name] = res
    for p in files.values():
        os.remove(p)
    return out


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--icgrep", required=True)
    ap.add_argument("--gnu-grep", default="/usr/bin/grep")
    ap.add_argument("--rg", default=shutil.which("rg") or "rg")
    ap.add_argument("--examples", default=os.path.join(here, "redos-examples.json"))
    ap.add_argument("--attacks", default=os.path.join(here, "attacks.json"))
    ap.add_argument("-o", "--out", default=os.path.join(here, "results.json"))
    ap.add_argument("--engines", default="icgrep,python,pcre2,ripgrep")
    ap.add_argument("--only")
    ap.add_argument("--max-size", type=int, default=24, help="largest size is 2^N bytes")
    ap.add_argument("--min-size", type=int, default=6, help="smallest size is 2^N bytes")
    ap.add_argument("--icgrep-arg", action="append", default=[],
                    help="an extra icgrep argument, such as --thread-num=1 (repeat for more)")
    ap.add_argument("--icgrep-max-size", type=int, default=28,
                    help="largest size for icgrep, 2^N bytes (it is too fast to time below)")
    a = ap.parse_args()
    entries = {e["id"]: e for e in json.load(open(a.examples, encoding="utf-8"))["entries"]}
    attacks = json.load(open(a.attacks, encoding="utf-8"))
    if a.only:
        keep = set(a.only.split(","))
        attacks = [x for x in attacks if x["id"] in keep]
    engines = a.engines.split(",")
    results = []
    tmp = tempfile.mkdtemp(prefix="redos-")
    try:
        for x in attacks:
            r = study(entries[x["id"]], x, engines, a, tmp)
            results.append(r)
            print(r["id"], " ".join(f"{k}:{v['class']}" for k, v in r["engines"].items()),
                  file=sys.stderr, flush=True)
            with open(a.out, "w", encoding="utf-8") as f:
                json.dump({"engines": engines, "results": results}, f, ensure_ascii=False, indent=1)
                f.write("\n")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
