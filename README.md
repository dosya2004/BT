# Wi-Fi 5 vs Wi-Fi 6 latency simulation (ns-3)

An [ns-3](https://www.nsnam.org) simulation that compares ping latency and loss of
**802.11ac (Wi-Fi 5)** and **802.11ax (Wi-Fi 6)**: one access point, *N* clients
around it. Each client pings the AP at a fixed interval; optional UDP background
traffic loads the network. One program (`sim/wifi-ping.cc`) covers both standards,
and every run appends one CSV row containing its full configuration and results.

```
sim/wifi-ping.cc     the simulation (ns-3.49)
run.sh               build / run / sweep / aggregate / test
tools/sweep.py       parallel parameter sweeps (resumable)
tools/aggregate.py   mean and 95% confidence interval per configuration
docker.sh, docker/   the same environment in a container
```

## Setup

**Native (macOS or Linux).** Needs a C++ compiler, CMake ≥ 3.25, Ninja and Python 3.

```bash
git clone --depth 1 --branch ns-3.49 https://gitlab.com/nsnam/ns-3-dev.git ~/ns-3.49
cd ~/ns-3.49
./ns3 configure --build-profile=optimized --disable-examples --disable-tests \
  --enable-modules="core;network;internet;wifi;mobility;internet-apps;applications;spectrum"
./ns3 build
```

Set `NS3_DIR` if ns-3 is somewhere other than `~/ns-3.49`.

**Docker.** `./docker.sh build` once (15–40 min), then use `./docker.sh` wherever
this README says `./run.sh`. The repository is mounted into the container, so results
appear in `./results` and code changes need no image rebuild. The native and Docker
builds give identical results.

Check the installation with `./run.sh test` (about 10 s).

## Usage

```bash
# One run (appends to results/results.csv unless --output is given)
./run.sh sim --standard=ac --numClients=20
./run.sh sim --standard=ax --numClients=20 --ofdma=false --mcs=max

# Sweep: every combination of comma-separated values, each repeated --runs times
./run.sh sweep --out=results/baseline --runs=10 \
    --standard=ac,ax --ofdma=true,false --numClients=5,10,20,40

# Summarise any result file again
./run.sh aggregate results/baseline/raw.csv

./run.sh help        # all program options with defaults
```

A sweep runs simulations in parallel (`--jobs`, default: number of CPUs), skips
combinations that do not apply (OFDMA options for 802.11ac), and can be stopped and
restarted with the same command: finished runs are kept. `--dry-run` lists what
would run. Results:

| File | Contents |
|---|---|
| `OUT/raw.csv` | one row per simulation |
| `OUT/summary.csv` | per configuration: mean, standard deviation and 95% CI of each metric |
| `OUT/runs/*.log` | full output of each simulation, for failures |

## Options

| Option | Default | Meaning |
|---|---|---|
| `--standard` | `ax` | `ac` (Wi-Fi 5) or `ax` (Wi-Fi 6) |
| `--numClients` | 10 | number of clients |
| `--distance` | 5 | client–AP distance (m); clients are evenly spaced on a circle |
| `--width` | 80 | channel width: 20, 40, 80, 160 MHz (5 GHz band) |
| `--mcs` | 7 | 0–9 (ac), 0–11 (ax), or `max` (highest valid for the width) |
| `--rateControl` | `constant` | `constant` (fixed `--mcs`) or `ideal` (SNR-based, ns-3 IdealWifiManager) |
| `--gi` | 800 | guard interval (ns): ac 400/800, ax 800/1600/3200 |
| `--ofdma` | `true` | ax only: DL/UL OFDMA through the AP's multi-user scheduler |
| `--muStas` | 4 | ax only: max clients per OFDMA transmission |
| `--ulOfdma` | `true` | ax only: trigger-based uplink OFDMA (with buffer status polling) |
| `--dlAck` | `su` | ax only: DL OFDMA acknowledgment: `su`, `mu-bar`, `aggr-mu-bar` |
| `--muEdcaTimer` | 0 | ax only: MU EDCA timer in ms (0 = off; rounded up to 8.192 ms steps) |
| `--muEdcaAifsn` | 0 | ax only: client AIFSN while the MU EDCA timer runs (0 = no EDCA access) |
| `--bgUpMbps` / `--bgDownMbps` | 0 | UDP background load **per client** (Mbit/s), up / down |
| `--interval` | 0.1 | ping interval per client (s) |
| `--size` | 1024 | ping payload (bytes) |
| `--duration` | 30 | measurement window (s) |
| `--warmup` | 1 | time between traffic start and measurement start (s) |
| `--drain` | 1 | time after the window for late replies (s) |
| `--staticArp` | `true` | pre-fill ARP caches (see methodology) |
| `--phy` | `auto` | ns-3 PHY model: `spectrum` when OFDMA is on, otherwise `yans` |
| `--assocTimeout` | 60 | fail if not all clients are associated by then (s) |
| `--run` | 1 | random-number run; use 1…*n* for independent replications |
| `--output` | `results.csv` | CSV file the row is appended to |

Exit codes: 0 success, 2 invalid option or output file, 3 association timeout.

## Output columns

The configuration columns repeat the options above (`mcs` is `ideal` with ideal rate
control; OFDMA columns are empty when OFDMA is off). Result columns:

| Column | Meaning |
|---|---|
| `assocTime` | simulated time when the last client associated (s) |
| `pingsSent`, `pingsReceived`, `lossPct` | pings sent in the window, replies to them, loss (%) |
| `rttMin`, `rttP50`, `rttP95`, `rttP99`, `rttMax` | RTT percentiles (ms, linear interpolation) |
| `rttMean`, `rttStd` | RTT mean and sample standard deviation (ms) |
| `bgUpRxMbps`, `bgDownRxMbps` | background traffic delivered in the window, all clients (Mbit/s) |
| `ppduTotal`, `ppduDlMu`, `ppduUlMu` | PHY transmissions in the window; of which DL / UL OFDMA |
| `wallSeconds` | real time the simulation took |

A CSV file is never mixed across versions: the program refuses to append to a file
whose header differs from its own.

## Methodology

**Timeline of a run.** Clients associate (the time this takes grows with *N*). Once
all are associated, pings and background traffic start, each client at a random
offset within one ping interval so they are not synchronised. After `--warmup` the
measurement window of `--duration` seconds begins. Only pings *sent* inside the
window count; their replies may arrive up to `--drain` seconds after it, later
replies count as lost. Traffic keeps running during the drain, so load does not
drop at the end of the window.

**Replications.** Runs with different `--run` values use independent random streams;
the same `--run` always gives the same result. Confidence intervals in the summary
treat runs as independent replications (Student's t, 95%). Use at least 5–10 runs.

**Fair comparison.** Both standards use the same channel, positions, MCS (unless
`--mcs=max` or ideal rate control) and guard interval. Control frames use the legacy
OFDM rate that matches the data MCS. ns-3 can only simulate OFDMA with its detailed
`spectrum` PHY; without OFDMA, the `spectrum` and simpler `yans` PHY give identical
results, so `ac` (yans) and `ax` with OFDMA (spectrum) remain comparable.

**Workarounds for ns-3 behaviour** (both are on purpose and should be mentioned when
reporting results):

- *Beacon-loss disassociation is disabled.* When many clients associate at once,
  ns-3's beacon watchdog disassociates some right after they associate, and after
  re-associating the AP silently drops their traffic. Nodes do not move here, so
  this detection is not needed.
- *ARP caches are pre-filled* (`--staticArp=true`). Otherwise every client's first
  ping triggers a broadcast ARP request; with many clients these collide and ns-3
  waits its 1 s ARP timeout, adding ~1000 ms outliers. Use `--staticArp=false` to
  include ARP.

## Limitations

- **Idealised radio channel:** log-distance path loss only. No fading, walls,
  interference from other networks or hidden nodes; one spatial stream per device.
  Loss comes mainly from collisions and queue overflow.
- **The OFDMA scheduler is ns-3's round-robin reference scheduler**, not a vendor
  implementation. OFDMA results depend strongly on its settings (`--muStas`,
  `--ulOfdma`, `--dlAck`, `--muEdcaTimer`, `--muEdcaAifsn`), which is why they are
  options. With light traffic, OFDMA's polling and trigger overhead increases ping
  latency. Under saturation (e.g. 50 clients with 2+2 Mbit/s each) the AP rarely wins
  the channel against the clients, so OFDMA is seldom scheduled (about 1% of PPDUs, see
  `ppduDlMu`/`ppduUlMu`), even with MU EDCA. Check those columns before attributing a
  result to OFDMA.
- **Not modelled:** MU-MIMO, BSS colouring / spatial reuse (single network), Target
  Wake Time, the 2.4 and 6 GHz bands.
- **Run time:** OFDMA with the spectrum PHY is much slower to simulate (minutes per run
  at 30+ clients). Shorten `--duration` for exploratory sweeps.
