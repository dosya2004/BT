#!/usr/bin/env python3
"""Run a simulation program (wifi-ping or library) over a parameter grid, in parallel.

Every --option=v1,v2,... that is not a sweep option below is passed to the
simulation; the sweep runs every combination of the values, each --runs times
with a different RNG run number.

    sweep.py --binary PATH --out DIR [--runs N] [--jobs J] [--dry-run]
             [--standard=ac,ax] [--numClients=5,10,20] [--ofdma=true,false] ...

Each run writes DIR/runs/<id>.csv and <id>.log. Finished runs are skipped when
the sweep is started again, so an interrupted sweep can simply be restarted.
At the end all rows are merged into DIR/raw.csv and summarised (mean and 95%
confidence interval per configuration) into DIR/summary.csv.

Only the Python standard library is used.
"""

import argparse
import hashlib
import itertools
import os
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import aggregate  # noqa: E402

# Options that only exist for Wi-Fi 6 / with OFDMA (union over both programs);
# they are dropped from combinations where they do not apply.
OFDMA_ONLY = ("muStas", "ulOfdma", "dlAck", "muEdcaTimer", "muEdcaAifsn")
AX_ONLY = ("ofdma", "obssPd", "wifi5ClientShare") + OFDMA_ONLY
RESERVED = ("run", "output")


def parse_grid(extra):
    grid = {}
    for arg in extra:
        if not arg.startswith("--") or "=" not in arg:
            sys.exit(f"error: expected --option=value[,value...], got {arg!r}")
        key, values = arg[2:].split("=", 1)
        if key in RESERVED:
            sys.exit(f"error: --{key} is set by the sweep; use --runs / --out instead")
        vals = [v.strip() for v in values.split(",") if v.strip()]
        if not vals:
            sys.exit(f"error: no values for --{key}")
        grid[key] = vals
    return grid


def expand(grid):
    """All combinations, with options that do not apply removed and duplicates dropped."""
    keys = list(grid)
    seen, configs = set(), []
    for combo in itertools.product(*(grid[k] for k in keys)):
        cfg = dict(zip(keys, combo))
        if cfg.get("standard", "ax") in ("ac", "wifi5", "5"):
            for k in AX_ONLY:
                cfg.pop(k, None)
        elif cfg.get("ofdma", "true").lower() in ("false", "0"):
            for k in OFDMA_ONLY:
                cfg.pop(k, None)
        key = tuple(sorted(cfg.items()))
        if key not in seen:
            seen.add(key)
            configs.append(cfg)
    return configs


def job_id(cfg, run):
    text = " ".join(f"{k}={v}" for k, v in sorted(cfg.items())) + f" run={run}"
    return hashlib.sha1(text.encode()).hexdigest()[:12]


def is_done(csv_path):
    try:
        with open(csv_path) as f:
            return sum(1 for line in f if line.strip()) == 2
    except FileNotFoundError:
        return False


def describe(cfg, run):
    return " ".join(f"{k}={v}" for k, v in cfg.items()) + f" run={run}"


def run_job(binary, cfg, run, runs_dir):
    jid = job_id(cfg, run)
    csv_path = runs_dir / f"{jid}.csv"
    log_path = runs_dir / f"{jid}.log"
    if csv_path.exists():
        csv_path.unlink()  # partial output of an interrupted run
    args = [binary] + [f"--{k}={v}" for k, v in cfg.items()] + [
        f"--run={run}", f"--output={csv_path}"]
    start = time.time()
    with open(log_path, "w") as log:
        log.write(" ".join(args) + "\n\n")
        log.flush()
        rc = subprocess.call(args, stdout=log, stderr=subprocess.STDOUT)
    ok = rc == 0 and is_done(csv_path)
    if not ok and csv_path.exists():
        csv_path.unlink()
    return ok, rc, time.time() - start, log_path


def merge(csv_paths, out_path):
    header, rows = None, []
    for p in csv_paths:
        with open(p) as f:
            lines = [l.rstrip("\n") for l in f if l.strip()]
        if header is None:
            header = lines[0]
        elif lines[0] != header:
            sys.exit(f"error: {p} has a different CSV header; use a new --out directory")
        rows.extend(lines[1:])
    with open(out_path, "w") as f:
        f.write(header + "\n" + "".join(r + "\n" for r in rows))
    return len(rows)


def sweep(binary, out, grid, runs, jobs, dry_run=False):
    configs = expand(grid)
    runs_dir = out / "runs"
    runs_dir.mkdir(parents=True, exist_ok=True)
    tasks = [(cfg, r) for cfg in configs for r in range(1, runs + 1)]
    todo = [(c, r) for c, r in tasks if not is_done(runs_dir / f"{job_id(c, r)}.csv")]
    print(f"{len(configs)} configurations x {runs} runs = {len(tasks)} simulations; "
          f"{len(tasks) - len(todo)} already done, {len(todo)} to run on {jobs} workers")
    if dry_run:
        for c, r in todo:
            print("  " + describe(c, r))
        return 0

    failures, done, t0 = [], 0, time.time()
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = {pool.submit(run_job, binary, c, r, runs_dir): (c, r) for c, r in todo}
        try:
            for fut in as_completed(futures):
                c, r = futures[fut]
                ok, rc, secs, log = fut.result()
                done += 1
                elapsed = time.time() - t0
                eta = elapsed / done * (len(todo) - done)
                status = "ok  " if ok else f"FAIL (exit {rc}, see {log})"
                print(f"[{done}/{len(todo)}] {status} {describe(c, r)}  "
                      f"{secs:.0f} s, ETA {eta / 60:.0f} min", flush=True)
                if not ok:
                    failures.append((c, r, log))
        except KeyboardInterrupt:
            print("\ninterrupted; finished runs are kept, restart the same command to resume")
            pool.shutdown(wait=False, cancel_futures=True)
            raise

    finished = [runs_dir / f"{job_id(c, r)}.csv" for c, r in tasks
                if is_done(runs_dir / f"{job_id(c, r)}.csv")]
    if finished:
        n = merge(finished, out / "raw.csv")
        groups = aggregate.summarise(aggregate.read_rows([out / "raw.csv"]))
        aggregate.write_summary(groups, out / "summary.csv")
        print(f"\n{n} rows -> {out / 'raw.csv'}\nsummary -> {out / 'summary.csv'}\n")
        aggregate.print_table(groups)
    if failures:
        print(f"\n{len(failures)} simulations failed:")
        for c, r, log in failures:
            print(f"  {describe(c, r)}  ({log})")
        return 1
    return 0


# ---------------------------------------------------------------- self-test

LIBRARY_SMALL = ["--students=8", "--apsX=2", "--apsY=1", "--roomX=20", "--roomY=12",
                 "--webShare=0.2", "--streamShare=0.3", "--callShare=0.3", "--bulkShare=0.1",
                 "--warmup=2"]


def selftest_library(binary, tmp, check):
    """Small library (2 APs, a dozen devices) for both standards."""
    print("\nRunning short library simulations...")
    grid = {"standard": ["ac", "ax"], "duration": ["3"]}
    for a in LIBRARY_SMALL:
        k, v = a[2:].split("=", 1)
        grid[k] = [v]
    rc = sweep(binary, tmp / "library", grid, runs=1, jobs=os.cpu_count() or 2)
    check("library sweep completes", rc == 0)
    rows = aggregate.read_rows([tmp / "library" / "raw.csv"]) if rc == 0 else []
    check("library: 2 rows", len(rows) == 2, f"{len(rows)} rows")
    for r in rows:
        s = r["standard"]
        check(f"library {s}: probe pings answered",
              int(r["pingsSent"]) > 0 and float(r["pingLossPct"]) < 5, f"loss {r['pingLossPct']} %")
        check(f"library {s}: video calls delivered",
              int(r["callPktsSent"]) > 0 and float(r["callLossPct"]) < 5,
              f"loss {r['callLossPct']} %")
        check(f"library {s}: streaming and downloads deliver data",
              float(r["streamRxMbps"]) > 0 and float(r["bulkRxMbps"]) > 0)
        ofdma_used = int(r["ppduDlMu"]) + int(r["ppduUlMu"]) > 0
        check(f"library {s}: OFDMA used only by Wi-Fi 6", ofdma_used == (s == "ax"))

    print("\nChecking library determinism...")
    outs = [tmp / "l1.csv", tmp / "l2.csv"]
    for out in outs:
        subprocess.run([binary, *LIBRARY_SMALL, "--duration=1", f"--output={out}"],
                       capture_output=True)
    strip = lambda p: [",".join(l.split(",")[:-1]) for l in open(p)]  # drop wallSeconds
    check("library: same run number gives identical results", strip(outs[0]) == strip(outs[1]))

    print("\nChecking library error handling...")
    for bad in (["--width=30"], ["--standard=ax", "--obssPd=-50"],
                ["--rateControl=thompson", "--apAntennas=4", "--staAntennas=2"],
                ["--webShare=0.9", "--streamShare=0.9"], ["--channels=5"]):
        p = subprocess.run([binary, *bad, f"--output={tmp / 'lbad.csv'}"],
                           capture_output=True, text=True)
        check(f"library rejects {' '.join(bad)}", p.returncode == 2, p.stderr.strip())
    p = subprocess.run([binary, "--duration=1", f"--output={tmp / 'd1.csv'}"],
                       capture_output=True, text=True)
    check("library refuses a wifi-ping CSV", p.returncode == 2, p.stderr.strip())


def selftest(binary, library=None):
    """Short end-to-end runs that check the programs and the tooling."""
    failures = []

    def check(name, cond, detail=""):
        print(f"  {'PASS' if cond else 'FAIL'}  {name}" + (f"  ({detail})" if detail else ""))
        if not cond:
            failures.append(name)

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        print("Running short simulations...")
        grid = {"standard": ["ac", "ax"], "ofdma": ["true", "false"], "numClients": ["4"],
                "duration": ["2"], "bgUpMbps": ["1"], "bgDownMbps": ["1"],
                "muEdcaTimer": ["50"]}
        rc = sweep(binary, tmp / "sweep", grid, runs=2, jobs=os.cpu_count() or 2)
        check("sweep completes", rc == 0)
        rows = aggregate.read_rows([tmp / "sweep" / "raw.csv"]) if rc == 0 else []
        check("3 configurations x 2 runs = 6 rows", len(rows) == 6, f"{len(rows)} rows")
        for r in rows:
            label = f"{r['standard']} ofdma={r['ofdma']} run={r['run']}"
            check(f"{label}: pings sent and answered",
                  int(r["pingsSent"]) > 0 and float(r["lossPct"]) < 5, f"loss {r['lossPct']} %")
            check(f"{label}: background traffic delivered",
                  float(r["bgUpRxMbps"]) > 3 and float(r["bgDownRxMbps"]) > 3)
            ofdma_used = int(r["ppduDlMu"]) + int(r["ppduUlMu"]) > 0
            check(f"{label}: OFDMA used only when enabled", ofdma_used == (r["ofdma"] == "true"))

        print("\nChecking determinism...")
        out1, out2 = tmp / "d1.csv", tmp / "d2.csv"
        for out in (out1, out2):
            subprocess.run([binary, "--numClients=3", "--duration=1", f"--output={out}"],
                           capture_output=True)
        strip = lambda p: [",".join(l.split(",")[:-1]) for l in open(p)]  # drop wallSeconds
        check("same run number gives identical results", strip(out1) == strip(out2))

        print("\nChecking error handling...")
        for bad in (["--standard=ac", "--mcs=10"], ["--standard=ax", "--gi=400"],
                    ["--width=30"], ["--standard=ax", "--phy=yans"],
                    ["--standard=ax", "--muEdcaAifsn=1"]):
            p = subprocess.run([binary, *bad, f"--output={tmp / 'bad.csv'}"],
                               capture_output=True, text=True)
            check(f"rejects {' '.join(bad)}", p.returncode == 2, p.stderr.strip())
        mismatch = tmp / "other.csv"
        mismatch.write_text("some,other,header\n")
        p = subprocess.run([binary, "--duration=1", f"--output={mismatch}"],
                           capture_output=True, text=True)
        check("refuses CSV with a different header", p.returncode == 2, p.stderr.strip())

        if library:
            selftest_library(library, tmp, check)

    print(f"\n{'ALL TESTS PASSED' if not failures else f'{len(failures)} TEST(S) FAILED'}")
    return 1 if failures else 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", required=True, help="compiled simulation program")
    ap.add_argument("--library-binary", help=argparse.SUPPRESS)  # for --selftest
    ap.add_argument("--out", type=Path, help="output directory")
    ap.add_argument("--runs", type=int, default=5, help="replications per configuration")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2,
                    help="parallel simulations (default: number of CPUs)")
    ap.add_argument("--dry-run", action="store_true", help="list the simulations only")
    ap.add_argument("--selftest", action="store_true", help=argparse.SUPPRESS)
    opts, extra = ap.parse_known_args()

    if opts.selftest:
        return selftest(opts.binary, opts.library_binary)
    if opts.out is None:
        ap.error("--out is required")
    if opts.runs < 1 or opts.jobs < 1:
        ap.error("--runs and --jobs must be >= 1")
    try:
        return sweep(opts.binary, opts.out, parse_grid(extra), opts.runs, opts.jobs,
                     opts.dry_run)
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
