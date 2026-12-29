#!/usr/bin/env python3
"""Summarize the results of run_study.py.

    python3 report.py results.json [more results files...] [--tsv results.tsv] [--md summary.md]

Several results files (for instance one for icgrep and one for the other
engines) are merged by pattern id.  The TSV has one line per pattern; the
Markdown file holds the tables that README.md quotes.
"""

import argparse
import collections
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import run_study  # noqa: E402  (classify, growth and slow_at, so that old results read the same)

ENGINE_ORDER = ["icgrep", "icgrep-1t", "python", "pcre2", "ripgrep"]


def load(paths, one_thread=None):
    merged = collections.OrderedDict()
    for p in paths + ([one_thread] if one_thread else []):
        for r in json.load(open(p, encoding="utf-8"))["results"]:
            m = merged.setdefault(r["id"], {k: v for k, v in r.items() if k != "engines"})
            eng = r["engines"]
            if p == one_thread:
                eng = {"icgrep-1t": eng["icgrep"]}
            m.setdefault("engines", {}).update(eng)
    for m in merged.values():
        for name, x in m["engines"].items():
            if x.get("unsupported"):
                continue
            base = 0.0 if name == "python" else (x.get("empty_time") or 0.0)
            if name == "icgrep-1t":
                continue  # timed at 64 and 256 MiB only
            x["growth"] = run_study.growth([(p["size"], p["time"]) for p in x["points"]], base)
            x["class"] = run_study.classify(x)
            x["slow_at"] = run_study.slow_at(x)
    return list(merged.values())


def mbps(res):
    """Throughput at the largest size that finished, less the empty-file time."""
    lo = res.get("largest_ok")
    if not lo or lo["time"] is None:
        return None
    net = lo["time"] - (res.get("empty_time") or 0.0)
    if net <= 0.001:
        return None
    return lo["size"] / net / 1e6


def short(s, n=60):
    s = s.replace("|", "\\|").replace("\n", "\\n").replace("\t", "\\t")
    return s if len(s) <= n else s[: n - 1] + "…"


def attack_text(a):
    def q(x):
        return json.dumps(x, ensure_ascii=False)
    return f"{q(a['prefix'])} + {q(a['pump'])}×k + {q(a['suffix'])}"


def size_text(n):
    if n is None:
        return "—"
    for unit, k in (("MiB", 1 << 20), ("KiB", 1 << 10)):
        if n >= k:
            return f"{n // k} {unit}"
    return f"{n} B"


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("results", nargs="+")
    ap.add_argument("--one-thread", help="results of icgrep run with --thread-num=1")
    ap.add_argument("--json", help="write the merged results here")
    ap.add_argument("--tsv", default=os.path.join(here, "results.tsv"))
    ap.add_argument("--md", default=os.path.join(here, "summary.md"))
    a = ap.parse_args()
    rows = load(a.results, a.one_thread)
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            # one pattern to a line, so that a rerun shows as a small diff
            f.write('{"engines": ' + json.dumps(ENGINE_ORDER) + ',\n "results": [\n')
            f.write(",\n".join(json.dumps(r, ensure_ascii=False, separators=(",", ":")) for r in rows))
            f.write("\n]}\n")
    engines = [e for e in ENGINE_ORDER if any(e in r["engines"] for r in rows)]

    # TSV, one line per pattern
    with open(a.tsv, "w", encoding="utf-8") as f:
        head = ["id", "role", "pattern", "attack"]
        for e in engines:
            head += [f"{e}_class", f"{e}_growth", f"{e}_slow_at", f"{e}_largest_size",
                     f"{e}_largest_time", f"{e}_count", f"{e}_note"]
        head += ["icgrep_empty_time", "icgrep_MBps"]
        f.write("\t".join(head) + "\n")
        for r in rows:
            cells = [r["id"], r["role"], r["pattern"], attack_text(r["attack"])]
            for e in engines:
                x = r["engines"].get(e, {})
                lo = x.get("largest_ok") or {}
                note = x.get("unsupported") or next((p.get("error") for p in x.get("points", [])
                                                     if p.get("error")), "")
                cells += [x.get("class", ""), x.get("growth", ""), x.get("slow_at", ""),
                          lo.get("size", ""), lo.get("time", ""), lo.get("count", ""), note or ""]
            ic = r["engines"].get("icgrep", {})
            t = mbps(ic)
            cells += [ic.get("empty_time", ""), f"{t:.0f}" if t else ""]
            f.write("\t".join("" if c is None else str(c).replace("\t", "\\t").replace("\n", "\\n")
                              for c in cells) + "\n")

    md = []
    # classes per engine and role
    md.append("### How each engine's time grows, by role of the pattern\n")
    classes = sorted({r["engines"][e]["class"] for r in rows for e in engines if e in r["engines"]},
                     key=lambda c: (c.split()[0] if c else ""))
    for e in engines:
        if e == "icgrep-1t":
            continue
        md.append(f"**{e}**\n")
        md.append("| class | " + " | ".join(["vulnerable", "fixed", "other", "schema", "all"]) + " |")
        md.append("|---|" + "---:|" * 5)
        cnt = collections.Counter()
        for r in rows:
            x = r["engines"].get(e)
            if x:
                c = x["class"]
                if c.startswith("error at") or c.startswith("gave up (limit) at"):
                    c = c.rsplit(" at ", 1)[0] + " (after some sizes)"
                cnt[(c, r["role"])] += 1
                cnt[(c, "all")] += 1
        for c in sorted({k[0] for k in cnt}):
            md.append(f"| {c} | " + " | ".join(str(cnt[(c, role)]) for role in
                                                ["vulnerable", "fixed", "other", "schema", "all"]) + " |")
        md.append("")

    md.append("### icgrep's throughput at 256 MiB (MB/s, less the empty-file time)\n")
    md.append("| threads | patterns | min | 5% | 10% | 25% | median | 75% | 90% | max |")
    md.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for e, label in (("icgrep", "default (4 here)"), ("icgrep-1t", "1")):
        v = sorted(t for r in rows for t in [mbps(r["engines"].get(e, {}))] if t)
        if v:
            q = [v[int(f * (len(v) - 1))] for f in (0, .05, .1, .25, .5, .75, .9, 1)]
            md.append(f"| {label} | {len(v)} | " + " | ".join(f"{x:.0f}" for x in q) + " |")
    md.append("")

    # side by side where a backtracker blows up
    md.append("### Patterns where a backtracking engine takes 2 s or more\n")
    md.append("Sizes are the smallest input that took 2 s or more (or hit the 10 s timeout); "
              "icgrep's time is at 256 MiB, and its throughput leaves out its empty-file time.\n")
    md.append("| id | pattern | attack | python | pcre2 | ripgrep | icgrep at 256 MiB |")
    md.append("|---|---|---|---|---|---|---|")
    blow = [r for r in rows if any(r["engines"].get(e, {}).get("slow_at") for e in ("python", "pcre2"))]
    blow.sort(key=lambda r: min(r["engines"].get(e, {}).get("slow_at") or 1 << 40 for e in ("python", "pcre2")))
    for r in blow:
        def cell(e):
            x = r["engines"].get(e)
            if not x:
                return ""
            if x["class"] == "rejected":
                return "rejected"
            if x["class"].startswith("gave up"):
                return x["class"]
            return size_text(x.get("slow_at")) if x.get("slow_at") else x["class"]
        ic = r["engines"].get("icgrep", {})
        lo = ic.get("largest_ok") or {}
        ict = "rejected" if ic.get("class") == "rejected" else (
            f"{lo.get('time')} s" + (f" ({mbps(ic):.0f} MB/s)" if mbps(ic) else "") if lo else ic.get("class", ""))
        md.append(f"| {r['id']} | `{short(r['pattern'], 45)}` | `{short(attack_text(r['attack']), 40)}` | "
                  f"{cell('python')} | {cell('pcre2')} | {cell('ripgrep')} | {ict} |")
    md.append("")

    # icgrep against ripgrep, both automaton based, at 16 MiB
    pairs = []
    for r in rows:
        ic, rg = r["engines"].get("icgrep", {}), r["engines"].get("ripgrep", {})
        ti = {p["size"]: p["time"] for p in ic.get("points", []) if p["status"] == "ok"}
        tr = {p["size"]: p["time"] for p in rg.get("points", []) if p["status"] == "ok"}
        n = 1 << 24
        if n in ti and n in tr:
            pairs.append((r, ti[n], tr[n], ti[n] - (ic.get("empty_time") or 0), tr[n] - (rg.get("empty_time") or 0)))
    if pairs:
        md.append("### icgrep and ripgrep at 16 MiB\n")
        md.append(f"Both engines finished 16 MiB on {len(pairs)} patterns.  icgrep was faster on "
                  f"{sum(1 for p in pairs if p[1] < p[2])} of them in wall time, and on "
                  f"{sum(1 for p in pairs if p[3] < p[4])} once each engine's empty-file time is taken off "
                  "(icgrep's is about 40 ms, ripgrep's about 4 ms).  The patterns where the "
                  "difference is largest in wall time:\n")
        md.append("| id | pattern | icgrep | ripgrep |")
        md.append("|---|---|---:|---:|")
        for p in sorted(pairs, key=lambda p: abs(p[1] - p[2]), reverse=True)[:15]:
            md.append(f"| {p[0]['id']} | `{short(p[0]['pattern'], 50)}` | {p[1]} s | {p[2]} s |")
        md.append("")

    # icgrep rejections
    md.append("### Patterns icgrep does not accept\n")
    md.append("| id | role | pattern | icgrep's message |")
    md.append("|---|---|---|---|")
    for r in rows:
        x = r["engines"].get("icgrep", {})
        if x.get("class") == "rejected" or x.get("class", "").startswith("error"):
            msg = x.get("unsupported") or next((p.get("error", "") for p in x.get("points", [])
                                                if p.get("error")), "")
            msg = msg.replace("icgrep ERROR: ", "").replace(
                "Regular expression engine preconditions not met: MatchEnds: ", "")
            md.append(f"| {r['id']} | {r['role']} | `{short(r['pattern'], 50)}` | {short(msg, 110)} |")
    md.append("")

    # slowest icgrep cases
    md.append("### icgrep's slowest cases at 256 MiB\n")
    md.append("| id | pattern | empty-file time | time at 256 MiB | growth b | MB/s | 1 thread: time, MB/s |")
    md.append("|---|---|---:|---:|---:|---:|---:|")
    ic_rows = [(r, r["engines"]["icgrep"]) for r in rows if "icgrep" in r["engines"]
               and r["engines"]["icgrep"].get("largest_ok")]
    ic_rows.sort(key=lambda t: -(t[1]["largest_ok"]["time"] or 0))
    for r, x in ic_rows[:20]:
        lo = x["largest_ok"]
        t = mbps(x)
        one = r["engines"].get("icgrep-1t", {})
        lo1 = one.get("largest_ok") or {}
        t1 = mbps(one)
        one_text = f"{lo1.get('time')} s, {t1:.0f}" if lo1 and t1 else ""
        md.append(f"| {r['id']} | `{short(r['pattern'], 50)}` | {x.get('empty_time')} | {lo['time']} "
                  f"({size_text(lo['size'])}) | {x.get('growth') or ''} | {f'{t:.0f}' if t else ''} | {one_text} |")
    md.append("")

    # icgrep compile cost
    et = sorted((x["empty_time"], r["id"], r["pattern"]) for r in rows
                for x in [r["engines"].get("icgrep", {})] if x.get("empty_time") is not None)
    if et:
        med = et[len(et) // 2][0]
        md.append("### icgrep's time on an empty file (start-up, with a warm object cache)\n")
        md.append(f"Median {med} s over {len(et)} patterns; the largest:\n")
        md.append("| id | pattern | empty-file time |")
        md.append("|---|---|---:|")
        for t, i, p in et[::-1][:10]:
            md.append(f"| {i} | `{short(p, 60)}` | {t} |")
        md.append("")

    # disagreements in match counts
    md.append("### Engines that disagree on whether the attack line matches\n")
    multi = [r["id"] for r in rows if "\n" in "".join(r["attack"][k] for k in ("prefix", "pump", "suffix"))]
    md.append("Compared at the largest size that the engines finished.  Left out: "
              + ", ".join(multi) + ", whose attacks hold line breaks, so that the grep tools "
              "count many short lines while Python searches one string.\n")
    md.append("| id | pattern | icgrep | python | pcre2 | ripgrep |")
    md.append("|---|---|---|---|---|---|")
    for r in rows:
        counts = {}
        for e in engines:
            x = r["engines"].get(e, {})
            for p in x.get("points", []):
                if p["status"] == "ok":
                    counts.setdefault(p["size"], {})[e] = p.get("count")
        diff = None
        if r["id"] in multi:
            continue
        for n in sorted(counts, reverse=True):
            vals = counts[n]
            if "icgrep" in vals and len(vals) >= 2 and len(set(vals.values())) > 1:
                diff = vals
                break
        if diff:
            md.append(f"| {r['id']} | `{short(r['pattern'], 50)}` | " +
                      " | ".join(str(diff.get(e, "")) for e in ["icgrep", "python", "pcre2", "ripgrep"]) + " |")
    md.append("")

    with open(a.md, "w", encoding="utf-8") as f:
        f.write("\n".join(md))
    print(f"{len(rows)} patterns; wrote {a.tsv} and {a.md}")


if __name__ == "__main__":
    main()
