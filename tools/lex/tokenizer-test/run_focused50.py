#!/usr/bin/env python3
"""Thesis evaluation on the ten 50 MiB inputs (eval/inputs50, made by make_inputs50.py).

Same protocol as run_focused.py (3 rounds x 5 timed calls, one discarded warm-up, equal threads,
cold caches, upper median) with changes forced by memory: HuggingFace materialises ~215 B per
token (2.6 GB for 11.5 M tokens), so a whole 50 MiB Amharic file (~48 M tokens) needs ~10 GB.
 * References are applied to pieces of ~1 MiB cut at safe pre-token boundaries (bench_bpe
   split_for_threads); HuggingFace encodes them in groups of at most 12 MiB, its model cache
   cleared before every group (outside the timer). Groups of one piece at a time (1 thread) or
   a batch (T threads). tiktoken: one string (1 thread) or one batch of all pieces (T threads).
 * Correctness: references and the tokenizer are compared as numpy arrays. tiktoken is run on
   the whole file; HuggingFace on pieces (a mismatch of piece-wise HF against whole-file
   tiktoken and the tokenizer would show up as a failure).
"""
import argparse, io, json, os, platform, statistics, subprocess, sys, time, importlib.util
from datetime import datetime, timezone
from pathlib import Path
import run_focused as rf

EVAL = rf.EVAL
ROOT = rf.ROOT
LANGS = rf.LANGS
INDIR = EVAL / "inputs50"
INPUTS = {n + "_50MB": INDIR / (n + "_50MB.txt") for n in ("val", "code", "multi", *LANGS)}
rf.INPUTS = INPUTS
GROUP_BYTES = 12 << 20
PIECE_BYTES = 1 << 20


def load_bench(tokenizer):
    spec = importlib.util.spec_from_file_location("bench_bpe", ROOT / "tools/lex/tokenizer-test/bench_bpe.py")
    b = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(b)
    b.TOKENIZER = str(tokenizer)
    b.MERGES = str(ROOT / "tools/lex/tokenizer_files/merges.txt")
    return b


def groups_of(pieces):
    out, cur, size = [], [], 0
    for p in pieces:
        n = len(p.encode("utf-8"))
        if cur and size + n > GROUP_BYTES:
            out.append(cur); cur, size = [], 0
        cur.append(p); size += n
    if cur:
        out.append(cur)
    return out


def worker(a):
    import numpy as np
    rf.versions()
    os.environ["RAYON_NUM_THREADS"] = str(a.thread)
    os.environ["TOKENIZERS_PARALLELISM"] = "true"
    affinity = None
    if hasattr(os, "sched_getaffinity"):   # Linux: every engine and child gets only the requested CPUs
        affinity = sorted(os.sched_getaffinity(0))[:a.thread]
        os.sched_setaffinity(0, affinity)
    from tokenizers import Tokenizer
    import tiktoken
    bench = load_bench(a.tokenizer)
    path = INPUTS[a.name]
    data = path.read_bytes()
    text = data.decode("utf-8", errors="strict")
    tok = Tokenizer.from_file(str(ROOT / "tools/lex/tokenizer_files/tokenizer.json"))
    enc = tiktoken.get_encoding("gpt2")
    pieces = bench.split_for_threads(text, max(1, len(data) // PIECE_BYTES))
    assert "".join(pieces) == text
    result = {"name": a.name, "threads": a.thread, "round": a.round, "bytes": len(data),
              "pieces": len(pieces), "versions": rf.versions(), "affinity": affinity}

    if a.worker == "check":
        return check(a, bench, tok, enc, text, data, pieces, result, np)

    groups = groups_of(pieces)
    result["hf_groups"] = len(groups)

    def timed(fn, setup=None):
        fn()  # one discarded warm-up
        s = []
        for _ in range(a.iters):
            s.append(fn())
        return {"bytes": len(data), "iters": a.iters, "min_ms": min(s), "median_ms": statistics.median(s),
                "mean_ms": statistics.fmean(s), "samples_ms": s}

    def hf_call():
        t = 0
        for g in groups:
            tok.model._clear_cache()
            t0 = time.perf_counter_ns()
            if a.thread > 1:
                r = tok.encode_batch(g)
            else:
                r = [tok.encode(p) for p in g]
            t += time.perf_counter_ns() - t0
            del r
        return t / 1e6

    def tik_call():
        t0 = time.perf_counter_ns()
        r = enc.encode_ordinary_batch(pieces, num_threads=a.thread) if a.thread > 1 else enc.encode_ordinary(text)
        t = time.perf_counter_ns() - t0
        del r
        return t / 1e6

    base_flags = rf.FLAGS + [f"--thread-num={a.thread}", f"-object-cache-dir={a.output / 'objcache'}"]
    functions = {"Parabix": lambda: bench.run_parabix(str(path), a.iters, base_flags + ["--bench-cold-cache"]),
                 "HF": lambda: timed(hf_call), "tiktoken": lambda: timed(tik_call)}
    order = list(functions)
    shift = (a.round - 1) % 3
    order = order[shift:] + order[:shift]
    result["engine_order"] = order
    result["timings"] = {}
    for engine in order:
        r = functions[engine]()
        if not r or r["bytes"] != len(data) or r["iters"] != a.iters:
            raise AssertionError(f"Invalid timing for {engine}: {r}")
        result["timings"][engine] = r
    return result


def run_ids(a, bench, flags, path, np, extra=()):
    r = subprocess.run([str(a.tokenizer), f"--merges={bench.MERGES}", *flags, *extra, str(path)],
                       capture_output=True)
    if r.returncode:
        raise RuntimeError(r.stderr[-2000:].decode("utf-8", "replace"))
    return r.stdout


def check(a, bench, tok, enc, text, data, pieces, result, np):
    import pandas as pd
    path = INPUTS[a.name]
    # <|endoftext|> in the text is one special token for HuggingFace and the tokenizer; tiktoken
    # splits it into ordinary tokens unless it is allowed (code_50MB holds the literal in comments).
    result["endoftext_occurrences"] = text.count("<|endoftext|>")
    tt = np.array(enc.encode(text, allowed_special={"<|endoftext|>"}), dtype=np.int32)
    hf_ids, hf_s, hf_e, base = [], [], [], 0
    for g in groups_of(pieces):
        for e, p in zip(tok.encode_batch(g), g):
            hf_ids.append(np.array(e.ids, dtype=np.int32))
            o = np.array(e.offsets, dtype=np.int64).reshape(-1, 2)
            hf_s.append(o[:, 0] + base); hf_e.append(o[:, 1] + base); base += len(p)
    hf = np.concatenate(hf_ids); hs = np.concatenate(hf_s); he = np.concatenate(hf_e)
    del hf_ids, hf_s, hf_e
    if not np.array_equal(hf, tt):
        raise AssertionError(f"HF (pieces) != tiktoken (whole): {len(hf)} vs {len(tt)}")
    result.update(tokens=int(len(tt)), refs_agree=True, configs={})
    del tt
    obj = a.output / "objcache"
    id_threads = [int(x) for x in a.id_threads.split(",")]
    widths = [0] if a.widths == "native" else [int(x) for x in a.widths.split(",")]
    big = max(id_threads)

    def tok_ids(thread, segment=0, width=0, offsets=None):
        # a private object cache per SIMD width, so one width never reuses another's compiled kernels
        cache = a.output / (f"objcache_w{width}" if width else "objcache")
        fl = rf.FLAGS + [f"--thread-num={thread}", f"-object-cache-dir={cache}"]
        if width:
            fl += [f"-BlockSize={width}"]
        if segment:
            fl += [f"--segment-size={segment}"]
        if offsets:
            fl = [x for x in fl if x != "--fast-emit"] + [f"--offsets={offsets}"]
        return run_ids(a, bench, fl, path, np)

    def cfg(label, thread, segment=0, width=0):
        raw = tok_ids(thread, segment, width)
        ids = np.fromstring(raw, dtype=np.int32, sep=" ")
        ok = bool(np.array_equal(ids, hf))
        result["configs"][label] = ok
        print(f"{'MATCH' if ok else 'MISMATCH'} {a.name} {label} tokens={len(ids)}", flush=True)
        if not ok:
            raise AssertionError(f"ID mismatch {a.name} {label}: {len(ids)} vs {len(hf)}")

    for w in widths:
        for t in id_threads:
            cfg(f"t{t}" + (f"_w{w}" if w else ""), t, width=w)
    if a.name in ("val_50MB", "code_50MB", "multi_50MB"):
        for s in (128, 1024, 4096):
            cfg(f"t{big}_seg{s}", big, s)
        cfg("t8_seg1024", 8, 1024)
    # pre-tokens: tokenizer's whole-file output against HF ByteLevel on the pieces
    from tokenizers.pre_tokenizers import ByteLevel
    out = rf.command([a.tokenizer, "--pretokenizer=bytelevel", f"-object-cache-dir={obj}", str(path)])
    pt = [x for x in out.split("\n") if x]
    del out
    bl = ByteLevel(add_prefix_space=False)
    pos = 0
    for p in pieces:
        ref = [x for x, _ in bl.pre_tokenize_str(p)]
        if pt[pos:pos + len(ref)] != ref:
            raise AssertionError(f"Pre-token mismatch in piece at pre-token {pos}")
        pos += len(ref)
    if pos != len(pt):
        raise AssertionError(f"Pre-token count: Parabix={len(pt)}, HF={pos}")
    result.update(pretokens=pos, pretokens_match=True)
    del pt
    print(f"MATCH {a.name} pretokens={pos}", flush=True)
    for mode in ("char", "byte"):
        raw = tok_ids(big, offsets=mode)
        df = pd.read_csv(io.BytesIO(raw), sep="\t", header=None, usecols=[0, 1, 2], dtype=np.int64)
        del raw
        v = df.to_numpy(); del df
        if not np.array_equal(v[:, 0], hf):
            raise AssertionError(f"{mode} offsets: ids differ")
        if mode == "char":
            if not (np.array_equal(v[:, 1], hs) and np.array_equal(v[:, 2], he)):
                raise AssertionError("Character offsets differ from HF")
        else:
            if v[0, 1] != 0 or v[-1, 2] != len(data) or np.any(v[:, 1] > v[:, 2]) or np.any(v[1:, 1] != v[:-1, 2]):
                raise AssertionError("Byte offsets do not tile the input")
        result[mode + "_offsets_match"] = True
        print(f"MATCH {a.name} {mode} offsets", flush=True)
        del v
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tokenizer", type=Path, default=ROOT / "build19/bin/tokenizer")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--threads", default="1,4")
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--iters", type=int, default=5)
    p.add_argument("--inputs", default="", help="comma list of input file paths (default: the ten files of "
                   "thesis/eval/inputs50); each input is named by its file name without .txt")
    p.add_argument("--only", default="", help="comma list of input names")
    p.add_argument("--skip-checks", action="store_true")
    p.add_argument("--widths", default="native", help="correctness block widths: native, or e.g. 512,256,128 on x86")
    p.add_argument("--id-threads", default=None, help="thread counts of the identifier checks (default: --threads)")
    p.add_argument("--worker", choices=["check", "bench"], help=argparse.SUPPRESS)
    p.add_argument("--name", help=argparse.SUPPRESS)
    p.add_argument("--thread", type=int, default=1, help=argparse.SUPPRESS)
    p.add_argument("--round", type=int, default=0, help=argparse.SUPPRESS)
    a = p.parse_args()
    a.output = a.output.resolve(); a.tokenizer = a.tokenizer.resolve()
    if a.inputs:
        chosen = {Path(x).stem: Path(x).resolve() for x in a.inputs.split(",") if x}
        INPUTS.clear()
        INPUTS.update(chosen)
    if a.worker:
        print(json.dumps(worker(a)))
        return
    names = [n for n in INPUTS if not a.only or n in a.only.split(",")]
    threads = [int(x) for x in a.threads.split(",")]
    if a.id_threads is None:
        a.id_threads = a.threads
    for path in [a.tokenizer, *[INPUTS[n] for n in names]]:
        if not path.is_file():
            p.error(f"Missing file: {path}")
    a.output.mkdir(parents=True, exist_ok=True)
    for sub in ("checks", "timings"):
        (a.output / sub).mkdir(exist_ok=True)
    meta = {"started_utc": datetime.now(timezone.utc).isoformat(), "platform": platform.platform(),
            "python": sys.version, "versions": rf.versions(),
            "commit": rf.command(["git", "-C", ROOT, "rev-parse", "HEAD"]).strip(),
            "source_status": rf.command(["git", "-C", ROOT, "status", "--short"]),
            "binary": str(a.tokenizer), "binary_sha256": rf.sha(a.tokenizer), "flags": rf.FLAGS,
            "threads": threads, "rounds": a.rounds, "iters": a.iters, "widths": a.widths, "id_threads": a.id_threads,
            "piece_bytes": PIECE_BYTES, "hf_group_bytes": GROUP_BYTES,
            "hf_cache": "cleared before every group of pieces, outside the timer", "parabix_cache": "cold",
            "round_statistic": f"upper median: sorted duration {a.iters // 2 + 1} of {a.iters}",
            "inputs": {n: {"path": str(INPUTS[n]), "bytes": INPUTS[n].stat().st_size, "sha256": rf.sha(INPUTS[n])} for n in names},
            "model_hashes": {n: rf.sha(ROOT / "tools/lex/tokenizer_files" / n) for n in ("tokenizer.json", "vocab.json", "merges.txt")}}
    for cmd in (["uname", "-a"], ["sysctl", "-n", "machdep.cpu.brand_string", "hw.memsize"], ["pmset", "-g", "batt"]):
        try:
            meta[" ".join(cmd)] = rf.command(cmd)
        except Exception as exc:
            meta[" ".join(cmd)] = str(exc)
    (a.output / "provenance.json").write_text(json.dumps(meta, indent=2) + "\n")

    def launch(kind, name, thread, round_no=0):
        stem = f"{name}_t{thread}_r{round_no}" if kind == "bench" else f"{name}"
        cmd = [sys.executable, __file__, "--worker", kind, "--name", name, "--thread", str(thread),
               "--round", str(round_no), "--iters", str(a.iters), "--tokenizer", str(a.tokenizer),
               "--output", str(a.output), "--widths", a.widths, "--id-threads", a.id_threads, "--inputs", a.inputs]
        r = subprocess.run(cmd, capture_output=True, text=True)
        (a.output / (stem + ".log")).write_text(r.stdout + "\n" + r.stderr)
        if r.returncode:
            raise RuntimeError(f"{kind} failed: {stem}: {r.stderr[-2000:]}")
        v = json.loads(r.stdout.strip().splitlines()[-1])
        (a.output / ("checks" if kind == "check" else "timings") / (stem + ".json")).write_text(json.dumps(v, indent=2) + "\n")
        if kind == "check":
            print(f"CHECKED {name} tokens={v['tokens']} configs={len(v['configs'])}", flush=True)
        else:
            print(f"TIMED r{round_no} {name} t{thread}: " + ", ".join(
                f"{e}={x['median_ms']:.2f}" for e, x in v["timings"].items()), flush=True)

    if not a.skip_checks:
        for n in names:
            launch("check", n, max(int(x) for x in a.id_threads.split(",")))
        print("ALL CORRECTNESS CHECKS PASSED; starting timings", flush=True)
    for rnd in range(1, a.rounds + 1):
        order = names if rnd % 2 else list(reversed(names))
        for n in order:
            for t in threads:
                launch("bench", n, t, rnd)
        rf.write_summary(a.output)
    meta["finished_utc"] = datetime.now(timezone.utc).isoformat()
    (a.output / "provenance.json").write_text(json.dumps(meta, indent=2) + "\n")
    print(f"COMPLETE: {a.output / 'summary.csv'}", flush=True)


if __name__ == "__main__":
    main()
