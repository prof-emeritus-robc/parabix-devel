#!/usr/bin/env python3
"""Serial, byte-preserving thesis evaluation on the ten selected inputs.

Requires tokenizers==0.23.3 and tiktoken==0.14.0. Each worker is a fresh
process so Rayon uses the requested thread count. Existing results and the
shared JIT object cache are never overwritten. See --help for Intel use.
"""
import argparse
import csv
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import time
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[3]
EVAL = ROOT / "tools/lex/thesis/eval"
FLAGS = """--pretokenizer=bytelevel --tail-from-bytes --tail-vocab-table
--tail-cache-pool --tail-scan-kernel --tail-emit-from-segs --tail-long-cache
--tail-batch-bpe --tail-hard-split --tail-simd-emit --skip-identity-normalize
--pretok-compress-classes --pretok-class-code --fast-emit --memsource-in-place
--pretok-byte-domain --pretok-utf8-classes --tail-unit-seed --pair-cuts=3
--len-scan=15""".split()
LANGS = "amharic hindi bengali arabic korean japanese chinese_simplified".split()
INPUTS = {"val_4MB": ROOT / "tools/lex/tokenizer_files/val_4MB.txt",
          **{n: EVAL / "inputs" / (n + ".txt") for n in ("code_4MB", "multi_4MB")},
          **{n: EVAL / "inputs/langs_4MB" / (n + "_4MB.txt") for n in LANGS}}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def command(cmd):
    r = subprocess.run([str(x) for x in cmd], capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError(f"Command failed ({r.returncode}): {cmd}\n{r.stderr[-3000:]}")
    return r.stdout


def versions():
    import tokenizers
    import tiktoken
    actual = {"tokenizers": tokenizers.__version__, "tiktoken": tiktoken.__version__}
    if actual != {"tokenizers": "0.23.3", "tiktoken": "0.14.0"}:
        raise RuntimeError(f"Version mismatch: {actual}; use the pinned requirements.")
    return actual


def worker(a):
    versions()
    os.environ["RAYON_NUM_THREADS"] = str(a.thread)
    os.environ["TOKENIZERS_PARALLELISM"] = "true"
    affinity = None
    if hasattr(os, "sched_getaffinity"):
        affinity = sorted(os.sched_getaffinity(0))[:a.thread]
        os.sched_setaffinity(0, affinity)
    from tokenizers import Tokenizer
    import tiktoken
    spec = importlib.util.spec_from_file_location("bench_bpe", ROOT / "tools/lex/tokenizer-test/bench_bpe.py")
    bench = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bench)
    bench.TOKENIZER = str(a.tokenizer)
    bench.MERGES = str(ROOT / "tools/lex/tokenizer_files/merges.txt")
    path = INPUTS[a.name]
    data = path.read_bytes()
    text = data.decode("utf-8", errors="strict")
    tok = Tokenizer.from_file(str(ROOT / "tools/lex/tokenizer_files/tokenizer.json"))
    enc = tiktoken.get_encoding("gpt2")
    cache_name = f"objcache_w{a.width}" if a.width else "objcache"
    base_flags = FLAGS + [f"--thread-num={a.thread}", f"-object-cache-dir={a.output / cache_name}"]
    flags = base_flags + ([f"-BlockSize={a.width}"] if a.width else [])
    if a.segment:
        flags += [f"--segment-size={a.segment}"]
    result = {"name": a.name, "threads": a.thread, "width": a.width,
              "segment": a.segment, "round": a.round, "bytes": len(data),
              "affinity": affinity, "versions": versions()}

    if a.worker == "check":
        hf = tok.encode(text)
        ids = [int(x) for x in command([a.tokenizer, f"--merges={bench.MERGES}", *flags, path]).split()]
        tt = enc.encode_ordinary(text)
        if ids != hf.ids or ids != tt:
            raise AssertionError(f"ID mismatch: Parabix={len(ids)}, HF={len(hf.ids)}, tiktoken={len(tt)}")
        result.update(tokens=len(ids), ids_match=True)
        del ids, tt
        if a.extended:
            # Check the full file, preserving CRLF and NUL, rather than selected lines.
            from tokenizers.pre_tokenizers import ByteLevel
            pt = command([a.tokenizer, "--pretokenizer=bytelevel",
                          f"-object-cache-dir={a.output / 'objcache_pretok'}", path]).split("\n")
            pt = [x for x in pt if x]
            ref_pt = [x for x, _ in ByteLevel(add_prefix_space=False).pre_tokenize_str(text)]
            if pt != ref_pt:
                raise AssertionError(f"Pre-token mismatch: Parabix={len(pt)}, HF={len(ref_pt)}")
            result.update(pretokens=len(pt), pretokens_match=True)
            del pt, ref_pt
            offset_flags = [x for x in base_flags if x != "--fast-emit"]
            for mode in ("char", "byte"):
                raw = command([a.tokenizer, f"--merges={bench.MERGES}", *offset_flags,
                               f"--offsets={mode}", path])
                rows = [tuple(map(int, line.split("\t")[:3])) for line in raw.splitlines() if line]
                del raw
                if mode == "char":
                    expected = list(zip(hf.ids, (x[0] for x in hf.offsets), (x[1] for x in hf.offsets)))
                    if rows != expected:
                        raise AssertionError("Character offsets or IDs differ from HF")
                    del expected
                else:
                    if [x[0] for x in rows] != hf.ids or not rows or rows[0][1] != 0 or rows[-1][2] != len(data):
                        raise AssertionError("Byte offset IDs or endpoints differ")
                    if any(x[1] > x[2] for x in rows) or any(x[2] != y[1] for x, y in zip(rows, rows[1:])):
                        raise AssertionError("Byte offsets do not tile the input")
                result[mode + "_offsets_match"] = True
                del rows
        return result

    chunks = bench.split_for_threads(text, 4 * a.thread) if a.thread > 1 else None
    result["chunks"] = len(chunks) if chunks else 1
    if chunks:
        whole = tok.encode(text).ids
        if [i for x in tok.encode_batch(chunks) for i in x.ids] != whole:
            raise AssertionError("HF batch split changes IDs")
        if [i for x in enc.encode_ordinary_batch(chunks, num_threads=a.thread) for i in x] != whole:
            raise AssertionError("tiktoken batch split changes IDs")
        del whole

    def timed(fn, setup=None):
        if setup:
            setup()
        fn()  # one discarded warm-up
        samples = []
        for _ in range(a.iters):
            if setup:
                setup()  # excluded from the encode timer
            start = time.perf_counter_ns()
            fn()
            samples.append((time.perf_counter_ns() - start) / 1e6)
        return {"bytes": len(data), "iters": a.iters, "min_ms": min(samples),
                "median_ms": statistics.median(samples), "mean_ms": statistics.fmean(samples),
                "samples_ms": samples}

    functions = {
        "Parabix": lambda: bench.run_parabix(str(path), a.iters, base_flags + ["--bench-cold-cache"]),
        "HF": lambda: timed(lambda: tok.encode_batch(chunks) if chunks else tok.encode(text), tok.model._clear_cache),
        "tiktoken": lambda: timed(lambda: enc.encode_ordinary_batch(chunks, num_threads=a.thread)
                                  if chunks else enc.encode_ordinary(text)),
    }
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


def write_summary(out):
    rows = [json.loads(p.read_text()) for p in sorted((out / "timings").glob("*.json"))]
    def round_median(row, engine):
        r = row["timings"][engine]
        # The native binary reports the upper median for even N. Use the same
        # order statistic for the baselines, whose individual samples are saved.
        samples = r.get("samples_ms")
        return sorted(samples)[len(samples) // 2] if samples else r["median_ms"]
    with (out / "summary.csv").open("w", newline="") as fh:
        w = csv.writer(fh)
        w.writerow(["input", "threads", "engine", "rounds", "measured_iterations", "bytes",
                    "min_ms", "median_of_round_medians_ms", "round_median_lo_ms", "round_median_hi_ms",
                    "median_MB_per_s", "median_speedup_vs_Parabix", "round_statistic"])
        for name in INPUTS:
            threads = sorted({r["threads"] for r in rows if r["name"] == name})
            for t in threads:
                cases = [r for r in rows if r["name"] == name and r["threads"] == t]
                pmed = statistics.median(round_median(r, "Parabix") for r in cases)
                for engine in ("Parabix", "tiktoken", "HF"):
                    v = [r["timings"][engine] for r in cases]
                    medians = [round_median(r, engine) for r in cases]
                    med = statistics.median(medians)
                    w.writerow([name, t, engine, len(v), sum(x["iters"] for x in v), cases[0]["bytes"],
                                f'{min(x["min_ms"] for x in v):.6f}', f"{med:.6f}",
                                f"{min(medians):.6f}", f"{max(medians):.6f}",
                                f'{cases[0]["bytes"] / med / 1000:.6f}', f"{med / pmed:.6f}", "upper_median"])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tokenizer", type=Path, default=ROOT / "build19/bin/tokenizer")
    p.add_argument("--output", type=Path, required=True, help="New directory; refuses to overwrite")
    p.add_argument("--threads", default="1,4", help="Use 1,3 on a three-vCPU Intel VM")
    p.add_argument("--widths", default="native", help="Correctness widths: native, or 512,256,128 on x86")
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--iters", type=int, default=5)
    p.add_argument("--summarize-only", action="store_true", help="Rebuild summary from saved worker samples")
    p.add_argument("--worker", choices=["check", "bench"], help=argparse.SUPPRESS)
    p.add_argument("--name", choices=list(INPUTS), help=argparse.SUPPRESS)
    p.add_argument("--thread", type=int, default=1, help=argparse.SUPPRESS)
    p.add_argument("--width", type=int, default=0, help=argparse.SUPPRESS)
    p.add_argument("--segment", type=int, default=0, help=argparse.SUPPRESS)
    p.add_argument("--round", type=int, default=0, help=argparse.SUPPRESS)
    p.add_argument("--extended", action="store_true", help=argparse.SUPPRESS)
    a = p.parse_args()
    a.output = a.output.resolve()
    a.tokenizer = a.tokenizer.resolve()
    if a.summarize_only:
        write_summary(a.output)
        provenance_path = a.output / "provenance.json"
        metadata = json.loads(provenance_path.read_text())
        metadata["round_statistic"] = (f"upper median: sorted duration {metadata['iters'] // 2 + 1} of "
                                       f"{metadata['iters']}; same for every engine")
        metadata["aggregation"] = (f"median of {metadata['rounds']} round upper medians; not pooled median of "
                                   f"{metadata['rounds'] * metadata['iters']} calls")
        provenance_path.write_text(json.dumps(metadata, indent=2) + "\n")
        print(a.output / "summary.csv")
        return
    if a.worker:
        print(json.dumps(worker(a)))
        return
    actual = versions()
    threads = [int(x) for x in a.threads.split(",")]
    widths = [0] if a.widths == "native" else [int(x) for x in a.widths.split(",")]
    if min(threads + [a.rounds, a.iters]) < 1:
        p.error("threads, rounds and iterations must be positive")
    for path in [a.tokenizer, *INPUTS.values()]:
        if not path.is_file():
            p.error(f"Missing file: {path}")
    a.output.mkdir(parents=True, exist_ok=False)
    for subdir in ("checks", "timings"):
        (a.output / subdir).mkdir()
    metadata = {"started_utc": datetime.now(timezone.utc).isoformat(), "platform": platform.platform(),
                "python": sys.version, "python_executable": sys.executable, "versions": actual,
                "commit": command(["git", "-C", ROOT, "rev-parse", "HEAD"]).strip(),
                "source_status": command(["git", "-C", ROOT, "status", "--short"]),
                "binary": str(a.tokenizer), "binary_sha256": sha(a.tokenizer), "flags": FLAGS,
                "threads": threads, "correctness_widths": widths, "rounds": a.rounds, "iters": a.iters,
                "hf_cache": "cleared before every timed encode, outside timer", "parabix_cache": "cold",
                "input_mode": "raw bytes, strict UTF-8, CR and NUL preserved",
                "round_statistic": f"upper median: sorted duration {a.iters // 2 + 1} of {a.iters}; same for every engine",
                "inputs": {n: {"path": str(f), "bytes": f.stat().st_size, "sha256": sha(f)} for n, f in INPUTS.items()},
                "model_hashes": {n: sha(ROOT / "tools/lex/tokenizer_files" / n)
                                 for n in ("tokenizer.json", "vocab.json", "merges.txt")}}
    for cmd in (["uname", "-a"], ["sysctl", "-n", "machdep.cpu.brand_string", "hw.memsize"],
                ["pmset", "-g", "batt"], ["pmset", "-g", "custom"], ["lscpu"]):
        try:
            metadata[" ".join(cmd)] = command(cmd)
        except (RuntimeError, FileNotFoundError) as exc:
            metadata[" ".join(cmd)] = str(exc)
    (a.output / "provenance.json").write_text(json.dumps(metadata, indent=2) + "\n")

    def launch(kind, name, thread, width=0, segment=0, round_no=0, extended=False):
        stem = f"{name}_t{thread}_w{width}_s{segment}_r{round_no}"
        cmd = [sys.executable, __file__, "--worker", kind, "--name", name, "--thread", str(thread),
               "--width", str(width), "--segment", str(segment), "--round", str(round_no),
               "--iters", str(a.iters), "--tokenizer", str(a.tokenizer), "--output", str(a.output)]
        if extended:
            cmd += ["--extended"]
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode:
            (a.output / (stem + ".error.txt")).write_text(r.stdout + "\n" + r.stderr)
            raise RuntimeError(f"{kind} failed: {stem}: {r.stderr[-2000:]}")
        value = json.loads(r.stdout)
        (a.output / ("checks" if kind == "check" else "timings") / (stem + ".json")).write_text(
            json.dumps(value, indent=2) + "\n")
        if kind == "check":
            print(f"MATCH {stem} tokens={value['tokens']} extended={extended}", flush=True)
        else:
            print(f"TIMED r{round_no} {name} t{thread}: " + ", ".join(
                f"{e} median={v['median_ms']:.3f} ms" for e, v in value["timings"].items()), flush=True)
        return value

    for name in INPUTS:
        for thread in threads:
            for width in widths:
                launch("check", name, thread, width=width,
                       extended=(thread == max(threads) and width == widths[0]))
    for name in list(INPUTS)[:3]:
        for segment in (128, 1024, 4096):
            launch("check", name, max(threads), segment=segment)
        launch("check", name, 8, segment=1024)
    print("ALL CORRECTNESS CHECKS PASSED; starting timings", flush=True)
    for round_no in range(1, a.rounds + 1):
        # Alternate the case order as well as rotating the engine order.
        names = list(INPUTS) if round_no % 2 else list(reversed(INPUTS))
        for name in names:
            for thread in threads:
                launch("bench", name, thread, round_no=round_no)
        write_summary(a.output)
    metadata["finished_utc"] = datetime.now(timezone.utc).isoformat()
    metadata["binary_sha256_after"] = sha(a.tokenizer)
    assert metadata["binary_sha256_after"] == metadata["binary_sha256"]
    (a.output / "provenance.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(f"COMPLETE: {a.output / 'summary.csv'}", flush=True)


if __name__ == "__main__":
    main()
