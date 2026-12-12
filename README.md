# Wi-Fi 5 vs Wi-Fi 6 in high-density environments (ns-3)

[ns-3](https://www.nsnam.org) simulations that compare **802.11ac (Wi-Fi 5)** and
**802.11ax (Wi-Fi 6)**. Two programs, each covering both standards; every run
appends one CSV row containing its full configuration and results.

- **`wifi-ping`**: the controlled experiment. One access point, *N* clients on a
  circle around it, every client pinging the AP; optional UDP background load.
- **`venue`**: realistic deployments. A university **library**, an open-plan
  **office** with meeting rooms, or a **lecture** hall, with several ceiling-mounted
  APs, walls or shelves, people with laptops and phones running web, video,
  video-call and download traffic at a light, typical or heavy level, and a wired
  network behind the APs. See [The venue scenarios](#the-venue-scenarios).

Around them:

- **Scenario files** (`scenarios/*.conf`) define every experiment, and every
  simulation saves the complete ns-3 configuration it used. See
  [Scenario files](#scenario-files).
- **An analytical cross-check** against Bianchi's model of 802.11 saturation
  throughput. See [Validation](#validation-against-bianchis-model).
- **A cost model** of the simulated deployments with sourced equipment prices. See
  [Cost](#cost).

```
sim/wifi-ping.cc      controlled single-AP ping experiment (ns-3.49)
sim/venue.cc          library / office / lecture hall scenarios (ns-3.49)
sim/sim-common.h      helpers shared by both
scenarios/*.conf      the experiments, as scenario files
costs/prices.conf     equipment and installation prices, with sources
run.sh                build / run / scenario / sweep / aggregate / cost / test
tools/sweep.py        parallel parameter sweeps (resumable)
tools/aggregate.py    mean and 95% confidence interval per configuration
tools/bianchi.py      Bianchi's analytical DCF model, compared with wifi-ping
tools/cost.py         cost per deployment, per device and per satisfied device
docker.sh, docker/    the same environment in a container
```

## Setup

**Native (macOS or Linux).** Needs a C++ compiler, CMake ≥ 3.25, Ninja and Python 3.

```bash
git clone --depth 1 --branch ns-3.49 https://gitlab.com/nsnam/ns-3-dev.git ~/ns-3.49
cd ~/ns-3.49
./ns3 configure --build-profile=optimized --disable-examples --disable-tests \
  --enable-modules="core;network;internet;wifi;mobility;internet-apps;applications;spectrum;propagation;point-to-point;config-store"
./ns3 build
```

Set `NS3_DIR` if ns-3 is somewhere other than `~/ns-3.49`. The first
`./run.sh build` (or any command that builds) applies the fix in `patches/` to the
ns-3 tree and recompiles its Wi-Fi module; see
[Workarounds](#workarounds-for-ns-3-behaviour-venue).

**Docker.** `./docker.sh build` once (15–40 min), then use `./docker.sh` wherever
this README says `./run.sh`. The repository is mounted into the container, so results
appear in `./results` and code changes need no image rebuild. The native and Docker
builds give identical results.

Check the installation with `./run.sh test` (a few minutes).

**Editor.** `.vscode/c_cpp_properties.json` points VS Code's C/C++ extension at the
ns-3 headers in `~/ns-3.49/build/include`, so `#include "ns3/..."` is not flagged.

## Usage

```bash
# Run an experiment defined in a scenario file (results/<name>/)
./run.sh scenario library-load
./run.sh scenario ping-density --runs=3      # command-line options override the file

# One simulation (appends to results/results.csv / results/venue.csv unless --output)
./run.sh sim --standard=ac --numClients=20
./run.sh venue --layout=office --standard=ax --load=heavy

# Ad-hoc sweep: every combination of comma-separated values, each --runs times
./run.sh sweep --out=results/baseline --runs=10 \
    --standard=ac,ax --ofdma=true,false --numClients=5,10,20,40
./run.sh sweep --program=venue --out=results/people --runs=5 \
    --standard=ac,ax --people=40,80,120

./run.sh aggregate results/baseline/raw.csv  # summarise a result file again
./run.sh cost results/library-aps/summary.csv --target=95
./run.sh bianchi --csv results/saturation/raw.csv
./run.sh help            # wifi-ping options with defaults
./run.sh help venue      # venue options
```

A sweep runs simulations in parallel (`--jobs`, default: number of CPUs), skips
combinations that do not apply (Wi-Fi 6 options for 802.11ac), and can be stopped and
restarted with the same command: finished runs are kept. `--dry-run` lists what
would run. Results:

| File | Contents |
|---|---|
| `OUT/raw.csv` | one row per simulation |
| `OUT/summary.csv` | per configuration: mean, standard deviation and 95% CI of each metric |
| `OUT/ns3-config/<id>.txt` | every ns-3 attribute of the configuration (see below) |
| `OUT/configurations.txt` | which `<id>` is which configuration |
| `OUT/<scenario>.conf` | copy of the scenario file the results came from |
| `OUT/runs/*.log` | full output of each simulation, for failures |

## Scenario files

Each experiment is a plain-text file in `scenarios/`: the program, the number of
replications, and the options; a comma-separated list means "each of these values",
and all combinations are simulated.

```ini
# scenarios/library-load.conf
program = venue
runs = 5
layout = library
standard = ac, ax
load = light, typical, heavy
duration = 20
```

| File | Program | What it answers |
|---|---|---|
| `ping-density` | wifi-ping | the thesis experiment (10 and 50 clients, 1024-byte pings every 100 ms, 80 MHz, MCS 7), Wi-Fi 6 with and without OFDMA |
| `ping-load` | wifi-ping | the same with no, light and heavy application traffic per client |
| `saturation` | wifi-ping | saturated throughput without aggregation, for the Bianchi comparison |
| `library-load`, `office-load`, `lecture-load` | venue | each venue at light, typical and heavy load |
| `library-density` | venue | 40–160 people in the library |
| `library-aps` | venue | 2–8 APs: how many each standard needs (input for `cost.py --target`) |
| `propagation-models` | venue | the same library under three path-loss models |
| `wifi6-features` | venue | OFDMA, BSS colouring / OBSS-PD and old Wi-Fi 5 devices on a Wi-Fi 6 network |

**The full ns-3 configuration.** Options in the scenario file are what the
experiment varies; everything else is an ns-3 default. To make every value
visible, each configuration's first run writes **all ns-3 attributes**, around
10 000 lines covering every node, device, MAC, PHY, queue and application
(ns-3's `ConfigStore`), to `OUT/ns3-config/<id>.txt`. Both programs also take
`--saveConfig=FILE` for a single run.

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
| `--aggregation` | `true` | A-MPDU/A-MSDU frame aggregation; `false` = one frame per transmission (Bianchi's model) |
| `--phy` | `auto` | ns-3 PHY model: `spectrum` when OFDMA is on, otherwise `yans` |
| `--assocTimeout` | 60 | fail if not all clients are associated by then (s) |
| `--run` | 1 | random-number run; use 1…*n* for independent replications |
| `--output` | `results.csv` | CSV file the row is appended to |
| `--saveConfig` | | write every ns-3 attribute of the run to this file |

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
| `staDataTx`, `staDataAcked` | data frames the clients transmitted (every attempt) and those acknowledged; 1 − acked/tx is the collision probability per attempt |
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
  Loss comes mainly from collisions and queue overflow. The `venue` program adds
  all of these except fading and hidden nodes beyond what the geometry produces.
- **The OFDMA scheduler is ns-3's round-robin reference scheduler**, not a vendor
  implementation. OFDMA results depend strongly on its settings (`--muStas`,
  `--ulOfdma`, `--dlAck`, `--muEdcaTimer`, `--muEdcaAifsn`), which is why they are
  options. With light traffic, OFDMA's polling and trigger overhead increases ping
  latency. Under saturation (e.g. 50 clients with 2+2 Mbit/s each) the AP rarely wins
  the channel against the clients, so OFDMA is seldom scheduled (about 1% of PPDUs, see
  `ppduDlMu`/`ppduUlMu`), even with MU EDCA. Check those columns before attributing a
  result to OFDMA.
- **Not modelled:** MU-MIMO, BSS colouring / spatial reuse (single network; see
  `venue`), Target Wake Time, the 2.4 and 6 GHz bands.
- **Run time:** OFDMA with the spectrum PHY is much slower to simulate (minutes per run
  at 30+ clients). Shorten `--duration` for exploratory sweeps.

## The venue scenarios

`./run.sh venue` simulates one of three high-density venues for either standard.
Every default below can be changed with an option (`./run.sh help venue`).

### Layouts (`--layout`)

| | `library` (default) | `office` | `lecture` |
|---|---|---|---|
| Floor | 40 × 25 m reading hall; the far 35% are book stacks: rows of 2 m tall shelves every 2 m, cross aisles at each end | 40 × 25 m open-plan desks; along one long side a row of 5 × 5 m meeting rooms with full-height walls | 25 × 18 m hall, seats from 3 m behind the front wall to the back |
| APs | 6 (3 × 2), one per 170 m² | 6 (3 × 2) | 4 (2 × 2) |
| People | 80 students, 1.5 devices each (everyone a laptop, half also a phone) | 70 staff, 2 devices each (laptop and phone) | 120 students, 1.5 devices each |
| Second zone (`--zoneShare`) | 10% standing in the stack aisles | 30% in the meeting rooms | — |
| Obstacles | each shelf row 7 dB (`--shelfLoss`), only for rays below 2 m | each wall 7 dB (`--wallLoss`) | none |

Size, AP grid and occupancy are options (`--roomX`, `--roomY`, `--apsX`, `--apsY`,
`--apHeight`, `--people`, `--devicesPerPerson`, `--zoneShare`).

**Channel plan:** 5 GHz without DFS, as many campus networks do, 40 MHz wide, 4
channels (38, 46, 151, 159; `--width`, `--channels`). With 6 APs some share a
channel with a neighbour (CSV column `coChannelAps`), so cells interfere, as in a
real dense deployment. Each AP picks the channel whose nearest co-channel AP is
farthest away, like a simple RRM.

**Wired network:** each AP has a 1 Gbit/s link to a gateway router; the gateway
reaches an internet server over a 10 Gbit/s link with 5 ms one-way delay
(`--wanDelay`).

### Radio

- **Path loss** (`--propagation`), all with log-normal shadowing, σ = 5 dB
  (`--shadowing`), and the obstacle losses above for every wall or shelf on the
  straight line between device and AP:

  | Model | Formula (d in m, at least 1 m) | Source |
  |---|---|---|
  | `tgax` (default) | 40.05 + 20 log10(fc/2.4 GHz) + 20 log10(min(d,10)) + [d>10] 35 log10(d/10) | IEEE 802.11ax enterprise scenario, IEEE 802.11-14/0980r16 |
  | `itu1238` | 20 log10(f/MHz) + 31 log10(d) − 28 | ITU-R P.1238, office, 5.2 GHz |
  | `logdistance` | free-space loss at 1 m + 30 log10(d) | log-distance, exponent 3 |

  The three models span optimistic to pessimistic indoor propagation, so a
  conclusion that holds under all three does not depend on one radio model (the
  `propagation-models` scenario).
- **Devices** transmit at 15 dBm, APs at 14 dBm (`--staTxPower`, `--apTxPower`;
  high-density deployments turn AP power down). APs have 4 antennas, laptops and
  phones 2 (`--apAntennas`, `--staAntennas`).
- **Association:** each device joins the AP it receives most strongly.
- **Rate control:** `ideal` by default, the best rate for the measured signal
  quality. With static devices, real rate control converges close to it. See
  [Workarounds](#workarounds-for-ns-3-behaviour-venue) for why not Minstrel.
- **Guard interval:** each standard's usual setting, 400 ns (short GI) for Wi-Fi 5
  and 800 ns for Wi-Fi 6 (`--gi`).
- **Wi-Fi 6 features:** BSS colouring with OBSS-PD spatial reuse at −72 dBm
  (`--obssPd`, 0 = off); optionally a share of older Wi-Fi 5-only devices on the
  Wi-Fi 6 network (`--wifi5ClientShare`); OFDMA (`--ofdma`, `--muStas`,
  `--ulOfdma`, `--muEdcaTimer`), **off by default**, see the limitations.

### Applications and load levels

Each device does one thing for the whole run, drawn at random. `--load` sets the
mix; any share given explicitly (`--webShare=0.5`) overrides the preset.

| Activity | Model | `light` | `typical` | `heavy` |
|---|---|---|---|---|
| Web browsing | 3GPP HTTP traffic model: pages with embedded objects, reading time between pages | 35% | 40% | 30% |
| Video streaming | TCP; a 4 s segment fetched at 4× the bitrate every 4 s; 5 Mbit/s average (`--streamMbps`) | 5% | 20% | 35% |
| Video call | UDP both ways, 1.5 Mbit/s each (`--callMbps`), 1200-byte packets | 2% | 10% | 20% |
| Large download | one TCP flow, as fast as possible | 2% | 5% | 10% |
| Idle | associated, no traffic | 56% | 25% | 5% |

*Light* is quiet reading and writing, *typical* a normal busy day, *heavy* online
lectures, group calls and exam-week downloads. The load therefore differs not just
in the number of devices but in what the applications need: bandwidth (streaming,
downloads), low and steady delay (calls) or short response times (web).

**Probes:** 2 per AP (`--probes`) at random desks ping the gateway 10 times a
second with 56-byte pings (`--pingInterval`, `--pingSize`, `--pingTarget=server` to
include the WAN), like a Wi-Fi monitoring sensor.

### Application requirements

A device is **satisfied** if its application got what it needs during the window:

| Activity | Requirement | Option | Basis |
|---|---|---|---|
| Video call | loss ≤ 1%, 95th-percentile one-way delay ≤ 150 ms and jitter ≤ 30 ms, in both directions | `--callMaxLoss`, `--callMaxDelay`, `--callMaxJitter` | ITU-T G.114 (150 ms one way); common VoIP/video-conferencing guidance for loss and jitter |
| Video streaming | ≥ 95% of the video data due in the window (outstanding at its start or sent during it) delivered by the end of the drain | `--streamMinPct` | a player that receives less than its bitrate stalls or drops quality |
| Web | every page in the window loaded within 3 s | `--webMaxLoad` | the usual threshold for page abandonment |

`usersRated` counts the devices with a requirement and something due in the
window (a call, video data or a web page); `usersOkPct` is the share of them that
were satisfied; `callOkPct`, `streamOkPct` and `webOkPct` break it down. Downloads have
no requirement (they take what is left) and are reported as throughput.

### Results (CSV columns)

| Column | Meaning |
|---|---|
| `devices`, `nWeb`, `nStream`, `nCall`, `nBulk`, `nIdle` | how many devices, and of each activity |
| `coChannelAps` | APs that share their channel with at least one other AP |
| `assocTime` | when the last device associated (s) |
| `usersRated` | devices whose requirements were checked, see above |
| `usersOkPct`, `callOkPct`, `streamOkPct`, `webOkPct` | satisfied devices (%), see above |
| `pingLossPct`, `pingP50/P95/P99`, `pingMean`, `pingMax`, `pingStd`, `pingCv` | probe ping loss (%), RTT (ms), and coefficient of variation (%) |
| `callLossPct` | video-call packets lost (%) |
| `callLatePct` | video-call packets later than `--callMaxDelay` one way (%) |
| `callDelayP50/P95/P99`, `callJitter` | one-way delay (ms); jitter = mean change between consecutive packets' delays (ms) |
| `webPages`, `webLoadMean/P50/P95` | pages loaded in the window, page load time (ms) |
| `streamDemandMbps`, `streamRxMbps`, `streamPct` | video bitrate demanded; received in the window; share of the video data due in the window that arrived (%) |
| `bulkRxMbps` | total download throughput (Mbit/s) |
| `ppduTotal`, `ppduDlMu`, `ppduUlMu` | PHY transmissions in the window; of which DL / UL OFDMA |

### Methodology (venue)

- **Same venue for both standards.** The floor plan, who sits where, each
  device's activity and the shadowing on each link depend only on `--run`, not on
  the standard. Wi-Fi 5 and Wi-Fi 6 runs with the same `--run` are a paired
  comparison of the same room, which removes much of the run-to-run noise.
- **Timeline:** all devices associate; traffic starts (each application at a
  random moment within its first seconds); after `--warmup` (5 s, so TCP and the
  players settle) the `--duration` window (30 s; 20 s in the scenario files)
  begins. Only packets *sent* in the window count; they may arrive up to `--drain`
  (1 s) later.

### Workarounds for ns-3 behaviour (venue)

These are deliberate and should be mentioned when reporting results:

- *ns-3 is patched* (`patches/ns-3.49-wifi-cca-update.patch`, applied by
  `./run.sh build` and in the Docker image). ns-3.49 has a bug in the receiver:
  when a frame it will not receive arrives while it is decoding another frame's
  header (typically a faint signal from behind a wall, or another cell's
  transmission), it re-evaluates "channel busy" against the −62 dBm energy
  threshold only, ends the busy period and drops to idle mid-reception. The next
  frame then starts a second, parallel reception and the simulation aborts
  ("Invalid WifiPhy state RX") or crashes, or, in builds without checks, may
  silently mis-handle receptions. It affects every layout, Wi-Fi 6 more often
  (its receiver has a second copy of the faulty code). The patch (about 30 lines
  in three files, marked `BT-PATCH`) keeps the receiver busy while a reception
  is in progress. Found with ns-3's debug build, whose internal checks catch the
  inconsistent state at its first occurrence.
- *Signals below the receiver sensitivity are not delivered* (ns-3's
  `MaxLossDb`): they could never be received (detecting a frame needs −82 dBm),
  lie 5 dB or more below the noise floor, and skipping them saves simulation time.
- *One radio medium per channel.* Each 5 GHz channel is its own ns-3 medium:
  co-channel interference between cells is modelled, adjacent-channel leakage
  is not.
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

### Limitations (venue)

- **Not modelled:** MU-MIMO; power saving (phones' sleep adds downlink delay in
  reality); Target Wake Time; roaming and moving people; the 2.4 and 6 GHz bands;
  other floors and neighbouring networks; adjacent-channel interference; DFS
  channels; fast fading.
- **Traffic is simplified:** each device does one activity for the whole run;
  video calls are constant-rate; the 3GPP web model's pages (tens of KB) are
  smaller than today's (a few MB), so page load times are optimistic.
- **OFDMA is off by default** because ns-3's round-robin OFDMA scheduler, a
  reference implementation and not a vendor's, collapses with tens of clients
  per AP. In the lecture hall at heavy load (47 devices per AP, one 3 s run),
  Wi-Fi 6 satisfied 98% of users without OFDMA, but only 26% with it: 16% of
  video-call packets were lost and 44% of the video data delivered, and downlink
  OFDMA alone was just as bad. Wi-Fi 5 satisfied 83%. With OFDMA on by default,
  the comparison would measure ns-3's scheduler rather than Wi-Fi 6. The
  `wifi6-features` scenario measures OFDMA's effect separately; see also the
  OFDMA notes in the [wifi-ping limitations](#limitations-wifi-ping).
- **Run time:** the default library (132 devices, 6 APs) needs about 3–4 CPU
  minutes per 10 simulated seconds, Wi-Fi 6 with OFDMA being the slower, so a
  scenario-file run (25 simulated seconds) takes roughly 8–10 minutes on one
  Apple-silicon core, more at heavy load. Sweeps run one simulation per core;
  `--dry-run` shows how many simulations a scenario has. Keep the computer awake
  for long sweeps (macOS: `caffeinate -i ./run.sh scenario ...`; a closed lid
  still sleeps).

## Validation against Bianchi's model

Simulation results are only as good as the simulator, so the Wi-Fi MAC is checked
against an independent analytical model: G. Bianchi, *Performance analysis of the
IEEE 802.11 distributed coordination function*, IEEE JSAC 18(3), 2000. It predicts
the throughput of *n* stations that always have a frame to send, from the
contention window, the collision probability and the frame timings.
`tools/bianchi.py` implements it with 802.11ac and 802.11ax frame durations.

The `saturation` scenario reproduces Bianchi's assumptions in `wifi-ping`:
uplink traffic far above capacity, one frame per transmission
(`--aggregation=false`), no OFDMA, and pings reduced to 16 bytes every 5 s. It
covers both standards, 20 and 80 MHz, MCS 0 and 7, and 1–30 clients, with 3 runs
each (144 simulations). The configurations span frames from about 0.1 to 2 ms,
and Wi-Fi 5 and Wi-Fi 6 frame timings differ in them, so agreement cannot be a
coincidence of one setting.

```bash
./run.sh scenario saturation
./run.sh bianchi --csv results/saturation/raw.csv
```

Two quantities are compared:

- **Throughput** checks the frame timings together with contention.
- **Collision probability per attempt** (*p*) is the core of Bianchi's model. In
  the simulation it is measured as 1 − acknowledged ÷ transmitted data frames
  (CSV columns `staDataTx`, `staDataAcked`).

| Standard | Width | MCS | Throughput, 1 client | Throughput, 2–30 clients | *p*, simulation − model |
|---|---|---|---|---|---|
| Wi-Fi 5 | 20 MHz | 0 | −0.1% | −3.1% to −1.3% | −0.030 to +0.005 |
| Wi-Fi 5 | 20 MHz | 7 | +0.8% | −3.2% to +0.3% | −0.014 to +0.007 |
| Wi-Fi 5 | 80 MHz | 0 | +0.3% | −3.8% to −1.6% | −0.015 to +0.005 |
| Wi-Fi 5 | 80 MHz | 7 | +1.5% | −3.3% to +1.8% | −0.014 to +0.005 |
| Wi-Fi 6 | 20 MHz | 0 | −0.4% | −5.3% to −1.7% | −0.026 to +0.003 |
| Wi-Fi 6 | 20 MHz | 7 | −0.6% | −5.3% to −1.0% | −0.013 to +0.006 |
| Wi-Fi 6 | 80 MHz | 0 | −0.5% | −5.8% to −2.1% | −0.016 to +0.005 |
| Wi-Fi 6 | 80 MHz | 7 | −0.6% | −5.9% to −1.3% | −0.014 to +0.007 |

**How to read it:**

- **One client** (no contention): ns-3 is within 1.5% of the model in all eight
  configurations. This independently confirms its frame and acknowledgement
  timings for both standards.
- **Several clients:** the collision probability matches the model within 0.03,
  for model values from 0.1 to 0.53, so ns-3's contention and backoff behave as
  the theory predicts. Throughput is within 4% for Wi-Fi 5 and 6% for Wi-Fi 6,
  always slightly below the model. The model idealises some timing (a collision
  costs exactly as long as a success; no retry limit; Wi-Fi 6 frames without
  padding or packet extension); this is the usual size of such differences.
- **The check found a flaw in the first attempt.** With the default 1024-byte
  pings every second, the simulation fell up to 9% short at 20 MHz MCS 0 with 30
  clients. The gap grew with the number of clients and shrank with capacity,
  because the pings and the AP's replies used up to ~9% of the airtime, which
  the model does not include. Reducing the pings removed it.

The self-test (`./run.sh test`) repeats a small version of this check.

## Cost

`tools/cost.py` prices each simulated deployment and relates it to the share of
satisfied devices:

- **APs**: one vendor's Wi-Fi 5 and Wi-Fi 6 models of the same class.
- **PoE switches**: enough for the APs' power draw.
- **Cabling**: one installed cable run per AP.
- **Energy**: over the equipment's lifetime.

Prices, with sources, are in `costs/prices.conf`; replace them with local quotes.
The defaults:

| Item | Wi-Fi 5 | Wi-Fi 6 | Source |
|---|---|---|---|
| Access point | UniFi AC Pro, USD 149, 9 W | UniFi U6 Pro, USD 159, 13 W | store.ui.com |
| PoE switch (16 PoE+ ports, 95 W) | USD 379 | USD 379 | store.ui.com (USW-24-PoE) |
| Cable run per AP | USD 225 | USD 225 | midpoint of USD 150–300 in vendor guides |
| Electricity, lifetime | 0.25 per kWh, 5 years | | assumption |

```bash
./run.sh scenario library-aps
./run.sh cost results/library-aps/summary.csv --target=95
```

The output has two parts:

- **Each configuration**: total cost, cost per device, and cost per *satisfied*
  device.
- **With `--target`**: for each standard and load, the cheapest AP count at which
  on average at least that share of devices is satisfied. This shows how many
  Wi-Fi 5 and how many Wi-Fi 6 APs the venue needs, and what they cost.

The equipment price difference between the generations is small (about 7% per
AP for this vendor). Whether Wi-Fi 6 is cheaper overall depends on whether it
needs fewer APs (and cable runs, which cost more than the APs) to satisfy the same
users. That is what the scenario measures.

## Other simulation tools

ns-3 was chosen because it is open source, widely used in research on Wi-Fi, and
models 802.11ax in detail (OFDMA, MU EDCA, BSS colouring and spatial reuse). Its
code can be inspected and every setting is recorded. Alternatives:

| Tool | Kind | Notes for this comparison |
|---|---|---|
| OMNeT++ with INET | open-source discrete-event simulator | strong for protocols and networks; 802.11 MAC/PHY models are less complete for 802.11ax features such as OFDMA |
| Komondor | open-source WLAN simulator | built for 802.11ax spatial reuse and channel bonding studies; simpler traffic and higher layers |
| MATLAB WLAN Toolbox | commercial | PHY waveforms and link-level performance per standard; system-level examples; no full TCP/IP stack |
| NetSim (Tetcos) | commercial discrete-event simulator | Wi-Fi 6 support, GUI-driven; licensed |
| Riverbed Modeler (formerly OPNET) | commercial | long used for enterprise network studies; licensed |
| Mininet-WiFi | emulator | runs the real Linux network stack over an emulated radio; timing is not cycle-accurate |
| Cisco Packet Tracer | teaching tool | configuration and topology training; does not model Wi-Fi timing or capacity |
| Ekahau, Hamina and other Wi-Fi planners | commercial RF planning | coverage and capacity heat maps for real floor plans; no packet-level simulation |

## Docker

`./docker.sh` mirrors `./run.sh` (see its header). After changing the module list
in `docker/Dockerfile`, rebuild the image with `./docker.sh build`.
