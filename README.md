# Wi-Fi 5 vs Wi-Fi 6 latency simulation (ns-3)

[ns-3](https://www.nsnam.org) simulations that compare **802.11ac (Wi-Fi 5)** and
**802.11ax (Wi-Fi 6)**. Two programs, each covering both standards; every run
appends one CSV row containing its full configuration and results.

- **`wifi-ping`**: the controlled experiment. One access point, *N* clients on a
  circle around it, every client pinging the AP; optional UDP background load.
- **`library`**: a realistic deployment. A busy university library with several
  ceiling-mounted APs, book stacks, students with laptops and phones running web,
  video, video-call and download traffic, and a wired network behind the APs. See
  [The library scenario](#the-library-scenario).

```
sim/wifi-ping.cc     controlled single-AP ping experiment (ns-3.49)
sim/library.cc       library scenario (ns-3.49)
sim/sim-common.h     helpers shared by both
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
  --enable-modules="core;network;internet;wifi;mobility;internet-apps;applications;spectrum;propagation;point-to-point"
./ns3 build
```

Set `NS3_DIR` if ns-3 is somewhere other than `~/ns-3.49`.

**Docker.** `./docker.sh build` once (15–40 min), then use `./docker.sh` wherever
this README says `./run.sh`. The repository is mounted into the container, so results
appear in `./results` and code changes need no image rebuild. The native and Docker
builds give identical results.

Check the installation with `./run.sh test` (a minute or two).

**Editor.** `.vscode/c_cpp_properties.json` points VS Code's C/C++ extension at the
ns-3 headers in `~/ns-3.49/build/include`, so `#include "ns3/..."` is not flagged.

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

# The library scenario: one run, and a sweep (note --program=library)
./run.sh library --standard=ax
./run.sh sweep --program=library --out=results/library --runs=5 \
    --standard=ac,ax --students=40,80,120
./run.sh help library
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

## Options (wifi-ping)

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

## Output columns (wifi-ping)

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

## Methodology (wifi-ping)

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

## Limitations (wifi-ping)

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

## The library scenario

`./run.sh library` simulates a busy university library during exam season, for
either standard. Every default below can be changed with an option
(`./run.sh help library`).

### The building

- **One open floor, 40 × 25 m** (`--roomX`, `--roomY`). The first 65% is a
  reading hall with desks; the far 35% (`--stacksShare`) is book stacks: rows of
  2 m tall shelves every 2 m (`--shelfSpacing`, `--shelfHeight`), with a cross
  aisle at each end.
- **6 access points** on the ceiling at 3 m, in a 3 × 2 grid (`--apsX`, `--apsY`,
  `--apHeight`): about one per 170 m², a usual high-density design.
- **Channel plan:** 5 GHz without DFS, as many campus networks do, 40 MHz wide,
  4 channels (38, 46, 151, 159; `--width`, `--channels`). With 6 APs, some APs
  share a channel with a neighbour (the CSV column `coChannelAps` says how many),
  so cells interfere, as in a real dense deployment. Each AP picks the channel
  whose nearest co-channel AP is farthest away, like a simple RRM.
- **Wired network:** each AP has a 1 Gbit/s link to a gateway router; the
  gateway reaches an internet server over a 10 Gbit/s link with 5 ms one-way delay
  (`--wanDelay`).

### Radio

- **Path loss:** the IEEE 802.11ax (TGax) *enterprise* model, the one the
  802.11ax task group used to evaluate dense indoor deployments
  (IEEE 802.11-14/0980r16):
  `PL(d) = 40.05 + 20·log10(fc/2.4) + 20·log10(min(d,10)) + [d>10]·35·log10(d/10) + 7·W` dB,
  with log-normal shadowing, σ = 5 dB (`--shadowing`). `W` counts walls; here every
  shelf row that blocks the line between a device and an AP (below shelf height)
  counts as one, with 7 dB (`--shelfLoss`).
- **Devices** transmit at 15 dBm, APs at 14 dBm (`--staTxPower`, `--apTxPower`;
  high-density deployments turn AP power down). APs have 4 antennas, laptops and
  phones 2 (`--apAntennas`, `--staAntennas`).
- **Association:** each device joins the AP it receives most strongly.
- **Rate control:** `ideal` by default, the best rate for the measured signal
  quality. With static devices, real rate control converges close to it. See
  [Workarounds](#workarounds-for-ns-3-behaviour-library) for why not Minstrel.
- **Guard interval:** each standard's usual setting, 400 ns (short GI) for Wi-Fi 5
  and 800 ns for Wi-Fi 6 (`--gi`).
- **Wi-Fi 6 features:** OFDMA (`--ofdma`, `--muStas`, `--ulOfdma`, `--muEdcaTimer`),
  BSS colouring with OBSS-PD spatial reuse at −72 dBm (`--obssPd`, 0 = off), and
  optionally a share of older Wi-Fi 5-only devices on the Wi-Fi 6 network
  (`--wifi5ClientShare`).

### People and traffic

- **80 students** (`--students`), 1.5 devices each on average (`--devicesPerStudent`:
  everyone has a laptop, half also use a phone), so 120 devices. 90% sit at a desk
  in the reading hall, 10% stand in the stacks (`--stacksStudentShare`).
- **Each device does one thing** for the whole run, drawn at random:

| Activity | Share | Model |
|---|---|---|
| Web browsing | 40% (`--webShare`) | 3GPP HTTP traffic model (pages with embedded objects, reading time between pages) |
| Video streaming | 20% (`--streamShare`) | TCP; a 4 s video segment fetched at 4× the bitrate every 4 s; 5 Mbit/s average (`--streamMbps`) |
| Video call | 10% (`--callShare`) | UDP both ways, 1.5 Mbit/s each (`--callMbps`), 1200-byte packets |
| Large download | 5% (`--bulkShare`) | one TCP flow, as fast as possible |
| Idle | the rest | associated, no traffic |

- **Probes:** 2 per AP (`--probes`) at random desks ping the gateway 10 times a
  second with 56-byte pings (`--pingInterval`, `--pingSize`, `--pingTarget=server` to
  include the WAN), like a Wi-Fi monitoring sensor.

### Results (CSV columns)

| Column | Meaning |
|---|---|
| `devices`, `nWeb`, `nStream`, `nCall`, `nBulk`, `nIdle` | how many devices, and of each activity |
| `coChannelAps` | APs that share their channel with at least one other AP |
| `assocTime` | when the last device associated (s) |
| `pingLossPct`, `pingP50/P95/P99`, `pingMean`, `pingMax` | probe ping loss (%) and RTT (ms) |
| `callLossPct` | video-call packets lost (%) |
| `callLatePct` | video-call packets later than 150 ms one way (%; ITU-T G.114 limit for interactive use) |
| `callDelayP50/P95/P99`, `callJitter` | one-way delay (ms); jitter = mean change between consecutive packets' delays (ms) |
| `webPages`, `webLoadMean/P50/P95` | pages loaded in the window, page load time (ms) |
| `streamDemandMbps`, `streamRxMbps`, `streamPct` | video bitrate demanded, delivered, and delivered/demanded (%) |
| `bulkRxMbps` | total download throughput (Mbit/s) |
| `ppduTotal`, `ppduDlMu`, `ppduUlMu` | PHY transmissions in the window; of which DL / UL OFDMA |

### Methodology (library)

- **Same room for both standards.** The room layout, who sits where, each
  device's activity and the shadowing on each link depend only on `--run`, not on
  the standard. Wi-Fi 5 and Wi-Fi 6 runs with the same `--run` are a paired
  comparison of the same library, which removes much of the run-to-run noise.
- **Timeline:** all devices associate; traffic starts (each application at a
  random moment within its first seconds); after `--warmup` (5 s, so TCP and the
  players settle) the `--duration` window (30 s) begins. Only packets *sent* in the
  window count; they may arrive up to `--drain` (1 s) later.

### Workarounds for ns-3 behaviour (library)

These are deliberate and should be mentioned when reporting results:

- *One radio medium per channel.* With all channels on one ns-3 spectrum medium,
  ns-3.49's PHY aborts ("Invalid WifiPhy state RX") on overlapping receptions from
  adjacent channels in large scenarios. Each channel is therefore its own medium:
  co-channel interference between cells is modelled, adjacent-channel leakage is
  not.
- *Rate control is `ideal`, not Minstrel.* ns-3's Minstrel-HT under-performs with
  802.11ax: one Wi-Fi 6 client got 164 Mbit/s with Minstrel against 316 Mbit/s
  with ideal rate control, while Wi-Fi 5 got 204 vs 216 Mbit/s. That would
  understate Wi-Fi 6 for reasons that have nothing to do with the standard.
  `--rateControl=minstrel` and `thompson` remain available; ns-3's Thompson
  sampling only works when APs and clients have the same number of antennas.
- *TCP buffers are 4 MB* (ns-3 default: 128 KB), as modern operating systems
  auto-tune them, so a streaming segment is not dropped by the application.
- *Beacon-loss disassociation is disabled and ARP caches are pre-filled*, for the
  same reasons as in `wifi-ping` (see [its methodology](#methodology-wifi-ping)).
- *APs route instead of bridging.* Each AP is its own IP subnet with a static
  route to the gateway; a real AP bridges to a VLAN. Forwarding takes no time in
  ns-3, so the measured delays are the same.

### Limitations (library)

- **Not modelled:** MU-MIMO; power saving (phones' sleep adds downlink delay in
  reality); Target Wake Time; roaming and moving people; the 2.4 and 6 GHz bands;
  other floors and neighbouring networks; adjacent-channel interference; DFS
  channels.
- **Traffic is simplified:** each device does one activity for the whole run;
  video calls are constant-rate; the 3GPP web model's pages (tens of KB) are
  smaller than today's (a few MB), so page load times are optimistic.
- **ns-3's round-robin OFDMA scheduler** is a reference implementation, not a
  vendor's; see the OFDMA notes in the [wifi-ping limitations](#limitations-wifi-ping).
- **Run time:** the default library (132 devices, 6 APs) needs about 3–4 CPU
  minutes per 10 simulated seconds, Wi-Fi 6 with OFDMA being the slower: roughly
  11 (Wi-Fi 5) to 14 (Wi-Fi 6) minutes per default run on one Apple-silicon core.
  Sweeps run one simulation per core; use a shorter `--duration` and fewer
  `--students` while exploring, and keep the computer awake for long sweeps
  (on macOS: `caffeinate -i ./run.sh sweep ...`; a closed lid still sleeps).
