#!/usr/bin/env python3
"""Build an attack input for every pattern of redos-examples.json.

An attack is a prefix, a pump and a suffix: the input of size n is
prefix + pump * k + suffix, with k chosen so that the line has about n
characters.  Candidates come from two places:

  * the pattern itself: for each repetition in the pattern (as Python's
    re parser reads it), the prefix is a short string that reaches the
    repetition, the pump is a short string that one pass of its body
    matches, and the suffix is one character that makes the match fail;
  * the attack strings that the sources print: the longest run of a short
    repeated unit in an attack string is taken as the pump, with the text
    before and after it as the prefix and the suffix.

Every candidate is timed with Python's backtracking re.search at growing
sizes, and the candidate that is slowest (the first to need more than
SLOW seconds, at the smallest size) is kept.  A candidate that does not
finish in TIMEOUT seconds wins outright.  Patterns that Python's re does
not accept get only the candidates from their sources' attack strings, or
a plain pump of 'a'.

    python3 attacks.py [redos-examples.json] [attacks.json] [-j JOBS]
"""

import argparse
import json
import multiprocessing as mp
from concurrent.futures import ProcessPoolExecutor
import os
import re
import sys
import time
import warnings

warnings.simplefilter("ignore")
try:
    import re._parser as sre_parse
    import re._constants as C
except ImportError:  # Python < 3.11
    import sre_parse
    import sre_constants as C

SLOW = 0.02        # seconds for one re.search: the candidate is slow enough
TIMEOUT = 1.0      # seconds: a candidate that takes longer wins outright
MAX_LEN = 4096     # longest candidate input tried
FAIL_CHARS = ["!", "_", " ", "0", "a", "X", ",", "#", "\t", "\u00e9"]
PROBE_CHARS = (list("abcxyzABXZ019_-. ,;:=/\\@#<>&\"'()[]{}*+?!$%~|^`\t")
               + [chr(c) for c in range(0x21, 0x7f)] + ["\u00e9", "\u4e2d"])

CATEGORY_TESTS = {
    C.CATEGORY_DIGIT: str.isdigit,
    C.CATEGORY_NOT_DIGIT: lambda c: not c.isdigit(),
    C.CATEGORY_SPACE: str.isspace,
    C.CATEGORY_NOT_SPACE: lambda c: not c.isspace(),
    C.CATEGORY_WORD: lambda c: c.isalnum() or c == "_",
    C.CATEGORY_NOT_WORD: lambda c: not (c.isalnum() or c == "_"),
}


def in_class(c, items):
    negate = False
    hit = False
    for op, av in items:
        if op is C.NEGATE:
            negate = True
        elif op is C.LITERAL:
            hit |= ord(c) == av
        elif op is C.RANGE:
            hit |= av[0] <= ord(c) <= av[1]
        elif op is C.CATEGORY:
            t = CATEGORY_TESTS.get(av)
            hit |= bool(t and t(c))
    return hit != negate


def class_chars(items, limit=3):
    out = [c for c in PROBE_CHARS if in_class(c, items)]
    return out[:limit] or ["a"]


class Gen:
    """Generate short strings that a parsed pattern matches."""

    def __init__(self):
        self.groups = {}

    def seq(self, items, variant=0):
        return "".join(self.node(op, av, variant) for op, av in items)

    def node(self, op, av, variant=0):
        if op is C.LITERAL:
            return chr(av)
        if op is C.NOT_LITERAL:
            return "a" if av != ord("a") else "b"
        if op is C.ANY:
            return "a"
        if op is C.IN:
            cs = class_chars(av)
            return cs[variant % len(cs)]
        if op is C.BRANCH:
            alts = av[1]
            return self.seq(alts[variant % len(alts)], variant // len(alts))
        if op is C.SUBPATTERN:
            gid, body = av[0], av[-1]
            s = self.seq(body, variant)
            if gid:
                self.groups[gid] = s
            return s
        if op in (C.MAX_REPEAT, C.MIN_REPEAT) or op is getattr(C, "POSSESSIVE_REPEAT", None):
            lo, hi, body = av
            k = lo if lo > 0 else 0
            return self.seq(body, variant) * k
        if op is getattr(C, "ATOMIC_GROUP", None):
            return self.seq(av, variant)
        if op is C.GROUPREF:
            return self.groups.get(av, "")
        return ""  # anchors, assertions, conditionals


def repeats(items, path=()):
    """Yield (path, node) for every repetition with an upper bound above 1."""
    for i, (op, av) in enumerate(items):
        here = path + (i,)
        if op in (C.MAX_REPEAT, C.MIN_REPEAT) or op is getattr(C, "POSSESSIVE_REPEAT", None):
            lo, hi, body = av
            if hi > 1:
                yield here, (op, av)
            yield from repeats(body, here + ("body",))
        elif op is C.SUBPATTERN:
            yield from repeats(av[-1], here + ("sub",))
        elif op is getattr(C, "ATOMIC_GROUP", None):
            yield from repeats(av, here + ("atomic",))
        elif op is C.BRANCH:
            for j, alt in enumerate(av[1]):
                yield from repeats(alt, here + ("alt", j))
        elif op in (C.ASSERT, C.ASSERT_NOT):
            yield from repeats(av[1], here + ("assert",))


def prefix_to(items, path, gen):
    """A string that the pattern matches up to the repetition at path."""
    i = path[0]
    s = gen.seq(items[:i])
    if len(path) == 1:
        return s
    op, av = items[i]
    kind = path[1]
    if kind == "body":
        return s + prefix_to(av[2], path[2:], gen)
    if kind == "sub":
        return s + prefix_to(av[-1], path[2:], gen)
    if kind == "atomic":
        return s + prefix_to(av, path[2:], gen)
    if kind == "alt":
        return s + prefix_to(av[1][path[2]], path[3:], gen)
    if kind == "assert":
        return s + prefix_to(av[1], path[2:], gen)
    return s


def rest_after(items, path, gen):
    """A string that the pattern matches after the repetition at path."""
    i = path[0]
    tail = gen.seq(items[i + 1:])
    if len(path) == 1:
        return tail
    op, av = items[i]
    kind = path[1]
    if kind == "body":
        inner = rest_after(av[2], path[2:], gen)
    elif kind == "sub":
        inner = rest_after(av[-1], path[2:], gen)
    elif kind == "atomic":
        inner = rest_after(av, path[2:], gen)
    elif kind == "alt":
        inner = rest_after(av[1][path[2]], path[3:], gen)
    elif kind == "assert":
        inner = ""
    else:
        inner = ""
    return inner + tail


def pattern_candidates(pattern):
    try:
        tree = sre_parse.parse(pattern)
    except Exception:
        return []
    items = list(tree)
    cands = []
    seen = set()
    for path, (op, av) in repeats(items):
        lo, hi, body = av
        g = Gen()
        try:
            pre = prefix_to(items, path, g)
            post = rest_after(items, path, g)
        except Exception:
            continue
        pumps = []
        for v in range(4):
            try:
                p = Gen().seq(body, v)
            except Exception:
                continue
            if p and p not in pumps:
                pumps.append(p)
        # pairs of variants pump overlapping alternatives such as (a|aa)+
        if len(pumps) >= 2:
            pumps.append(pumps[0] + pumps[1])
        for p in pumps[:5]:
            for f in FAIL_CHARS:
                for suffix in (f, post + f):
                    key = (pre, p, suffix)
                    if key not in seen:
                        seen.add(key)
                        cands.append({"prefix": pre, "pump": p, "suffix": suffix,
                                      "from": "pattern"})
    return cands


def source_candidates(entry):
    """Candidates from the attack strings the sources print."""
    cands = []
    for cit in entry.get("citations", []):
        text = cit.get("attack") or ""
        for tok in re.split(r",\s+|;\s+|\s+\(", text):
            tok = tok.strip()
            if len(tok) < 4 or len(tok) > 400:
                continue
            best = None
            for unit in range(1, 7):
                for m in re.finditer(r"((.{%d}))\2{3,}" % unit, tok, re.S):
                    reps = len(m.group(0)) // unit
                    cover = reps * unit
                    if best is None or cover > best[0]:
                        best = (cover, m.start(), m.group(2), reps)
            if best:
                cover, start, unit_s, reps = best
                cands.append({"prefix": tok[:start], "pump": unit_s,
                              "suffix": tok[start + cover:] or "!", "from": "source"})
    return cands


def build(c, n):
    k = max(1, (n - len(c["prefix"]) - len(c["suffix"])) // len(c["pump"]))
    return c["prefix"] + c["pump"] * k + c["suffix"]


def _worker(conn):
    rx = None
    while True:
        msg = conn.recv()
        if msg is None:
            return
        if msg[0] == "compile":
            rx = re.compile(msg[1])
            conn.send("ok")
        else:
            s = msg[1]
            t0 = time.perf_counter()
            rx.search(s)
            conn.send(time.perf_counter() - t0)


class Timer:
    """Times re.search in a child process that can be killed."""

    def __init__(self, pattern):
        self.pattern = pattern
        self.start()

    def start(self):
        self.parent, child = mp.Pipe()
        self.proc = mp.Process(target=_worker, args=(child,), daemon=True)
        self.proc.start()
        self.parent.send(("compile", self.pattern))
        self.parent.recv()

    def time(self, s):
        self.parent.send(("search", s))
        if self.parent.poll(TIMEOUT):
            return self.parent.recv()
        self.proc.kill()
        self.proc.join()
        self.start()
        return None

    def close(self):
        try:
            self.parent.send(None)
        except Exception:
            pass
        self.proc.join(1)
        self.proc.kill()


def score(timer, c):
    """(length at which re.search took SLOW, time at that length)."""
    n = 32
    t = 0.0
    while n <= MAX_LEN:
        t = timer.time(build(c, n))
        if t is None:
            return (n, float("inf"))
        if t >= SLOW:
            return (n, t)
        n *= 2
    return (MAX_LEN * 4, t)


def choose(entry):
    pid, pattern = entry["id"], entry["pattern"]
    cands = source_candidates(entry) + pattern_candidates(pattern)
    try:
        re.compile(pattern)
        python_ok = True
    except Exception as ex:
        python_ok = False
        err = str(ex)
    if not python_ok:
        c = cands[0] if cands else {"prefix": "", "pump": "a", "suffix": "!", "from": "default"}
        return {"id": pid, "attack": c, "python": "unsupported: " + err,
                "candidates": len(cands)}
    if not cands:
        cands = [{"prefix": "", "pump": "a", "suffix": "!", "from": "default"}]
    timer = Timer(pattern)
    best, best_s = None, None
    try:
        for c in cands:
            s = score(timer, c)
            # smaller length first, then the longer time
            if best is None or (s[0], -s[1]) < (best_s[0], -best_s[1]):
                best, best_s = c, s
            if s[1] == float("inf") and s[0] <= 64:
                break
    finally:
        timer.close()
    return {"id": pid, "attack": best, "python": "ok",
            "slow_at": best_s[0], "slow_time": None if best_s[1] == float("inf") else round(best_s[1], 4),
            "candidates": len(cands)}


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("examples", nargs="?", default=os.path.join(here, "redos-examples.json"))
    ap.add_argument("out", nargs="?", default=os.path.join(here, "attacks.json"))
    ap.add_argument("-j", "--jobs", type=int, default=max(1, os.cpu_count() // 2))
    ap.add_argument("--only", help="comma-separated ids")
    a = ap.parse_args()
    entries = json.load(open(a.examples, encoding="utf-8"))["entries"]
    if a.only:
        keep = set(a.only.split(","))
        entries = [e for e in entries if e["id"] in keep]
    with ProcessPoolExecutor(a.jobs) as pool:
        out = []
        for i, r in enumerate(pool.map(choose, entries)):
            out.append(r)
            print(f"{r['id']} {r.get('slow_at')} {json.dumps(r['attack'], ensure_ascii=False)[:90]}",
                  file=sys.stderr, flush=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
        f.write("\n")


if __name__ == "__main__":
    main()
