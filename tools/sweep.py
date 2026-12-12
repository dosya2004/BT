#!/usr/bin/env python3
"""Run a simulation program (wifi-ping or venue) over a parameter grid, in parallel.

Every --option=v1,v2,... that is not a sweep option below is passed to the
simulation; the sweep runs every combination of the values, each --runs times
with a different RNG run number.

    sweep.py --binary PATH --out DIR [--runs N] [--jobs J] [--dry-run]
             [--standard=ac,ax] [--numClients=5,10,20] [--ofdma=true,false] ...
    sweep.py --binary PATH --scenario scenarios/library-load.conf [--out DIR] ...

A scenario file holds the same grid as "option = value, value, ..." lines, plus
"program = wifi-ping|venue" and optionally "runs = N"; # starts a comment.
Options that vary together are written "a/b = 1/10, 2/20" (here: two
combinations, not four); the same works on the command line (--a/b=1/10,2/20).
Options given on the command line override the file.

Each run writes DIR/runs/<id>.csv and <id>.log. Finished runs are skipped when
the sweep is started again, so an interrupted sweep can simply be restarted.
For each configuration, DIR/ns3-config/<id>.txt lists every ns-3 attribute the
simulation used (ns-3 ConfigStore), and the scenario file is copied to DIR.
At the end all rows are merged into DIR/raw.csv and summarised (mean and 95%
confidence interval per configuration) into DIR/summary.csv.

Only the Python standard library is used.
"""

import argparse
import hashlib
import itertools
import os
import shutil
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


def read_scenario(path):
    """Returns (program, runs or None, grid) from a scenario file."""
    program, runs, grid = None, None, {}
    for n, line in enumerate(Path(path).read_text().splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        if "=" not in line:
            sys.exit(f"error: {path}:{n}: expected 'option = value[, value...]'")
        key, values = (x.strip() for x in line.split("=", 1))
        if key == "program":
            program = values
        elif key == "runs":
            runs = int(values)
        elif key in RESERVED:
            sys.exit(f"error: {path}:{n}: {key} is set by the sweep")
        elif key in grid:
            sys.exit(f"error: {path}:{n}: {key} given twice")
        else:
            vals = [v.strip() for v in values.split(",") if v.strip()]
            if not vals:
                sys.exit(f"error: {path}:{n}: no values for {key}")
            grid[key] = vals
    if program not in ("wifi-ping", "venue"):
        sys.exit(f"error: {path}: needs 'program = wifi-ping' or 'program = venue'")
    return program, runs, grid


def check_paired(grid):
    for key, vals in grid.items():
        n = key.count("/") + 1
        for v in vals:
            if v.count("/") + 1 != n:
                sys.exit(f"error: {key} = ...{v}...: expected {n} values separated by '/'")


def expand(grid):
    """All combinations, with options that do not apply removed and duplicates dropped."""
    check_paired(grid)
    keys = list(grid)
    seen, configs = set(), []
    for combo in itertools.product(*(grid[k] for k in keys)):
        cfg = {}
        for k, v in zip(keys, combo):
            cfg.update(zip(k.split("/"), v.split("/")))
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


def config_id(cfg):
    return job_id(cfg, 0)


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
    if run == 1:
        attrs = runs_dir.parent / "ns3-config" / f"{config_id(cfg)}.txt"
        attrs.parent.mkdir(exist_ok=True)
        args.append(f"--saveConfig={attrs}")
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
    with open(out / "configurations.txt", "w") as f:
        f.write("# ns3-config/<id>.txt lists every ns-3 attribute of that configuration\n")
        for c in configs:
            f.write(f"{config_id(c)}  {describe(c, 1)[:-6]}\n")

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

VENUE_SMALL = ["--people=8", "--apsX=2", "--apsY=1", "--roomX=20", "--roomY=12",
               "--webShare=0.2", "--streamShare=0.3", "--callShare=0.3", "--bulkShare=0.1",
               "--warmup=2"]


def selftest_venue(binary, tmp, check):
    """Small venues (2 APs, a dozen devices) for both standards and every layout."""
    print("\nRunning short venue simulations...")
    # 5 s: every video stream fetches at least one segment (one every 4 s).
    grid = {"standard": ["ac", "ax"], "layout": ["library", "office", "lecture"],
            "duration": ["5"], "ofdma": ["true"]}
    for a in VENUE_SMALL:
        k, v = a[2:].split("=", 1)
        grid[k] = [v]
    rc = sweep(binary, tmp / "venue", grid, runs=1, jobs=os.cpu_count() or 2)
    check("venue sweep completes", rc == 0)
    rows = aggregate.read_rows([tmp / "venue" / "raw.csv"]) if rc == 0 else []
    check("venue: 6 rows", len(rows) == 6, f"{len(rows)} rows")
    for r in rows:
        s = f"{r['layout']} {r['standard']}"
        check(f"{s}: probe pings answered",
              int(r["pingsSent"]) > 0 and float(r["pingLossPct"]) < 5, f"loss {r['pingLossPct']} %")
        check(f"{s}: video calls delivered",
              int(r["callPktsSent"]) > 0 and float(r["callLossPct"]) < 5,
              f"loss {r['callLossPct']} %")
        check(f"{s}: streaming and downloads deliver data",
              float(r["streamRxMbps"] or 0) > 0 and float(r["bulkRxMbps"] or 0) > 0)
        check(f"{s}: share of satisfied users reported", r["usersOkPct"] != "")
        ofdma_used = int(r["ppduDlMu"]) + int(r["ppduUlMu"]) > 0
        check(f"{s}: OFDMA used only by Wi-Fi 6", ofdma_used == (r["standard"] == "ax"))
    p = subprocess.run([sys.executable, str(Path(__file__).with_name("cost.py")),
                        str(tmp / "venue" / "summary.csv"), "--target", "50"],
                       capture_output=True, text=True)
    check("cost model runs on the venue summary",
          p.returncode == 0 and "Cheapest deployment" in p.stdout, p.stderr.strip()[-200:])
    configs = list((tmp / "venue" / "ns3-config").glob("*.txt"))
    check("venue: ns-3 attributes saved per configuration",
          len(configs) == 6 and all(p.stat().st_size > 10000 for p in configs))

    print("\nChecking load presets and propagation models...")
    for extra in (["--load=light"], ["--load=heavy"], ["--propagation=itu1238"],
                  ["--propagation=logdistance"]):
        out = tmp / f"v{extra[0][2:].replace('=', '-')}.csv"
        args = [binary, *(a for a in VENUE_SMALL if "Share" not in a), "--duration=1", *extra,
                f"--output={out}"]
        p = subprocess.run(args, capture_output=True, text=True)
        row = aggregate.read_rows([out])[0] if p.returncode == 0 else {}
        key, val = extra[0][2:].split("=")
        check(f"venue runs with {extra[0]}", row.get(key) == val, p.stderr.strip()[-200:])

    print("\nChecking venue determinism...")
    outs = [tmp / "l1.csv", tmp / "l2.csv"]
    for out in outs:
        subprocess.run([binary, *VENUE_SMALL, "--duration=1", f"--output={out}"],
                       capture_output=True)
    strip = lambda p: [",".join(l.split(",")[:-1]) for l in open(p)]  # drop wallSeconds
    check("venue: same run number gives identical results", strip(outs[0]) == strip(outs[1]))

    print("\nChecking venue error handling...")
    for bad in (["--width=30"], ["--standard=ax", "--obssPd=-50"],
                ["--rateControl=thompson", "--apAntennas=4", "--staAntennas=2"],
                ["--webShare=0.9", "--streamShare=0.9"], ["--channels=5"],
                ["--layout=stadium"], ["--load=extreme"], ["--propagation=free"],
                ["--layout=lecture", "--zoneShare=0.3"]):
        p = subprocess.run([binary, *bad, f"--output={tmp / 'lbad.csv'}"],
                           capture_output=True, text=True)
        check(f"venue rejects {' '.join(bad)}", p.returncode == 2, p.stderr.strip())
    p = subprocess.run([binary, "--duration=1", f"--output={tmp / 'd1.csv'}"],
                       capture_output=True, text=True)
    check("venue refuses a wifi-ping CSV", p.returncode == 2, p.stderr.strip())


def selftest(binary, venue=None):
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

        print("\nChecking saturation without aggregation (Bianchi validation)...")
        import bianchi
        out = tmp / "sat.csv"
        for n in (1, 10):
            subprocess.run([binary, "--standard=ac", "--aggregation=false", f"--numClients={n}",
                            "--bgUpMbps=150", "--size=16", "--interval=1", "--duration=2",
                            f"--output={out}"],
                           capture_output=True)
        rows = aggregate.read_rows([out])
        check("aggregation=false runs", len(rows) == 2, f"{len(rows)} rows")
        for r in rows:
            n = int(r["numClients"])
            model, p_model = bianchi.throughput(n, "ac", 80, 7, 800)
            sim = float(r["bgUpRxMbps"])
            p_sim = 1 - int(r["staDataAcked"]) / int(r["staDataTx"])
            check(f"{n} saturated clients: throughput within 10% of Bianchi's model",
                  abs(sim - model) / model < 0.10, f"sim {sim:.1f}, model {model:.1f} Mbit/s")
            check(f"{n} saturated clients: collision probability within 0.05 of the model",
                  abs(p_sim - p_model) < 0.05, f"sim {p_sim:.3f}, model {p_model:.3f}")

        print("\nChecking scenario files...")
        scen = tmp / "s.conf"
        scen.write_text("# test\nprogram = wifi-ping\nruns = 1\nstandard = ac, ax\n"
                        "numClients = 2\nduration = 1\nofdma = false\n"
                        "bgUpMbps/bgDownMbps = 0/0, 1/2\n")
        prog, runs, grid = read_scenario(scen)
        check("scenario file parsed", prog == "wifi-ping" and runs == 1 and
              grid["standard"] == ["ac", "ax"], f"{prog} {runs} {grid}")
        p = subprocess.run([sys.executable, __file__, "--binary", binary, "--scenario", str(scen),
                            "--out", str(tmp / "scen")], capture_output=True, text=True)
        rows = aggregate.read_rows([tmp / "scen" / "raw.csv"]) if p.returncode == 0 else []
        check("scenario sweep runs, paired options vary together",
              sorted((r["bgUpMbps"], r["bgDownMbps"]) for r in rows) ==
              [("0.000", "0.000")] * 2 + [("1.000", "2.000")] * 2, p.stdout[-300:])
        check("scenario copied next to the results", (tmp / "scen" / "s.conf").exists())

        if venue:
            selftest_venue(venue, tmp, check)

    print(f"\n{'ALL TESTS PASSED' if not failures else f'{len(failures)} TEST(S) FAILED'}")
    return 1 if failures else 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--binary", required=True, help="compiled simulation program")
    ap.add_argument("--venue-binary", help=argparse.SUPPRESS)  # for --selftest
    ap.add_argument("--scenario", type=Path, help="scenario file (see scenarios/)")
    ap.add_argument("--out", type=Path, help="output directory")
    ap.add_argument("--runs", type=int, help="replications per configuration (default: "
                    "the scenario's, otherwise 5)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2,
                    help="parallel simulations (default: number of CPUs)")
    ap.add_argument("--dry-run", action="store_true", help="list the simulations only")
    ap.add_argument("--selftest", action="store_true", help=argparse.SUPPRESS)
    opts, extra = ap.parse_known_args()

    if opts.selftest:
        return selftest(opts.binary, opts.venue_binary)
    grid, runs = {}, None
    if opts.scenario:
        program, runs, grid = read_scenario(opts.scenario)
        if program not in Path(opts.binary).name:
            ap.error(f"{opts.scenario} is for {program}, but --binary is {opts.binary}")
        if opts.out is None:
            opts.out = Path("results") / opts.scenario.stem
    grid.update(parse_grid(extra))
    runs = opts.runs or runs or 5
    if opts.out is None:
        ap.error("--out is required")
    if runs < 1 or opts.jobs < 1:
        ap.error("--runs and --jobs must be >= 1")
    if opts.scenario and not opts.dry_run:
        opts.out.mkdir(parents=True, exist_ok=True)
        shutil.copy(opts.scenario, opts.out / opts.scenario.name)
    try:
        return sweep(opts.binary, opts.out, grid, runs, opts.jobs, opts.dry_run)
    except KeyboardInterrupt:
        return 130


if __name__ == "__main__":
    sys.exit(main())
