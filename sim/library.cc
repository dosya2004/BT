/*
 * Wi-Fi 5 (802.11ac) vs Wi-Fi 6 (802.11ax) in a busy university library, ns-3.49.
 *
 * Building: one open floor (default 40 x 25 m): a reading hall with desks and,
 * at one end, book stacks (rows of 2 m tall shelves). Ceiling-mounted access
 * points (default 3 x 2 grid, 3 m high) share a small non-DFS 5 GHz channel
 * plan, so some of them are co-channel neighbours as in real dense deployments.
 * Each AP is wired to a gateway router; the gateway reaches an "internet"
 * server over a WAN link.
 *
 * Radio: TGax enterprise path loss (IEEE 802.11-14/0980r16) with log-normal
 * shadowing; each shelf between a client and an AP adds wall-like loss. Every
 * client joins the AP it hears best. Multi-antenna APs and clients, SNR-based
 * rate adaptation, and for Wi-Fi 6 optionally OFDMA, BSS colouring with OBSS-PD
 * spatial reuse, and a share of Wi-Fi 5-only clients.
 *
 * People: students sit at random desks (a few stand in the stacks); some carry
 * a second device. Each device runs one of: web browsing (3GPP HTTP model),
 * video streaming (TCP, segment by segment), a video call (UDP both ways),
 * a large download (TCP), or nothing. Dedicated probe devices ping the
 * gateway like a monitoring sensor.
 *
 * Measured over a window that starts after every device has associated and the
 * traffic has warmed up: ping RTT and loss, video-call one-way delay, jitter and
 * loss, web page load time, streaming and download throughput. One CSV row with
 * the configuration and the results is appended to --output.
 *
 * Exit codes: 0 ok, 2 invalid arguments / output file, 3 association timeout.
 */

#include "sim-common.h"

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-apps-module.h"
#include "ns3/internet-module.h"
#include "ns3/mobility-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/propagation-module.h"
#include "ns3/spectrum-module.h"
#include "ns3/wifi-module.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <unordered_map>

using namespace ns3;
using bt::Num;

namespace
{

// ---------------------------------------------------------------- configuration

struct SimConfig
{
    std::string standard = "ax";

    // Building and people.
    double roomX = 40.0;              // floor length (m); the stacks are at the far end
    double roomY = 25.0;              // floor width (m)
    double stacksShare = 0.35;        // share of the floor length taken by book stacks
    double shelfSpacing = 2.0;        // distance between shelf rows (m)
    double shelfHeight = 2.0;         // shelves block rays below this height (m)
    double shelfLoss = 7.0;           // loss per shelf crossed (dB)
    uint32_t apsX = 3;                // AP grid
    uint32_t apsY = 2;
    double apHeight = 3.0;            // ceiling mount (m)
    uint32_t students = 80;
    double devicesPerStudent = 1.5;   // e.g. 1.5 = half the students also use a phone
    double stacksStudentShare = 0.1;  // students standing in the stacks
    uint32_t probes = 0;              // ping probes; 0 = 2 per AP

    // Radio.
    uint32_t width = 40;              // channel width (MHz)
    uint32_t channels = 4;            // distinct channels in the plan (non-DFS)
    double apTxPower = 14.0;          // dBm
    double staTxPower = 15.0;         // dBm
    uint32_t apAntennas = 4;          // = spatial streams
    uint32_t staAntennas = 2;
    std::string rateControl = "ideal"; // ideal | thompson | minstrel | constant
    std::string mcs = "7";            // with --rateControl=constant
    std::string gi = "auto";          // ns; auto = 400 (ac, short GI) / 800 (ax)
    double shadowing = 5.0;           // log-normal shadowing std dev (dB), 0 = off

    // Wi-Fi 6 only.
    bool ofdma = true;
    uint32_t muStas = 4;
    bool ulOfdma = true;
    double muEdcaTimer = 0.0;         // ms, 0 = off
    double obssPd = -72.0;            // dBm, -82..-62; 0 = no BSS colouring / spatial reuse
    double wifi5ClientShare = 0.0;    // share of devices that only support Wi-Fi 5

    // Traffic.
    double webShare = 0.40;
    double streamShare = 0.20;
    double callShare = 0.10;
    double bulkShare = 0.05;          // the rest is idle
    double streamMbps = 5.0;          // average video bitrate
    double callMbps = 1.5;            // per direction
    double pingInterval = 0.1;        // s
    uint32_t pingSize = 56;           // bytes (ping's default)
    std::string pingTarget = "gateway"; // gateway | server
    double wanDelay = 5.0;            // one-way gateway <-> server (ms)

    // Timing.
    double warmup = 5.0;              // traffic before measuring (s)
    double duration = 30.0;           // measurement window (s)
    double drain = 1.0;               // after the window (s)
    double assocTimeout = 120.0;      // s
    uint32_t run = 1;
    std::string output = "library.csv";

    // Resolved by Validate().
    bool isAx = true;
    uint32_t giNs = 800;
    uint32_t mcsValue = 7;
    uint32_t numDevices = 0;
};

const std::map<uint32_t, std::vector<uint16_t>> kChannelPlan = {
    // 5 GHz channels without DFS (UNII-1 and UNII-3), alternating between the
    // two sub-bands so that consecutive entries are not adjacent in frequency.
    {20, {36, 149, 40, 153, 44, 157, 48, 161, 165}},
    {40, {38, 151, 46, 159}},
    {80, {42, 155}},
    {160, {50}}, // includes DFS channels; there is no non-DFS 160 MHz channel
};

std::string
Validate(SimConfig& c)
{
    std::ostringstream err;
    if (c.standard == "wifi5" || c.standard == "5") c.standard = "ac";
    if (c.standard == "wifi6" || c.standard == "6") c.standard = "ax";
    if (c.standard != "ac" && c.standard != "ax") return "--standard must be ac or ax";
    c.isAx = c.standard == "ax";

    if (c.roomX < 5 || c.roomY < 5) return "--roomX and --roomY must be >= 5 m";
    if (c.stacksShare < 0 || c.stacksShare > 0.8) return "--stacksShare must be 0..0.8";
    if (c.shelfSpacing < 1) return "--shelfSpacing must be >= 1 m";
    if (c.shelfLoss < 0) return "--shelfLoss must be >= 0";
    if (c.apsX == 0 || c.apsY == 0 || c.apsX * c.apsY > 60) return "--apsX x --apsY must be 1..60";
    if (c.apHeight <= 1) return "--apHeight must be > 1 m";
    if (c.students == 0) return "--students must be > 0";
    if (c.devicesPerStudent < 1 || c.devicesPerStudent > 3)
        return "--devicesPerStudent must be 1..3";
    if (c.stacksStudentShare < 0 || c.stacksStudentShare > 1)
        return "--stacksStudentShare must be 0..1";
    if (c.stacksStudentShare > 0 && c.stacksShare == 0)
        return "--stacksStudentShare needs --stacksShare > 0";
    if (c.probes == 0) c.probes = 2 * c.apsX * c.apsY;
    c.numDevices = static_cast<uint32_t>(std::lround(c.students * c.devicesPerStudent));
    if (c.numDevices + c.probes > 250 * c.apsX * c.apsY) return "too many devices per AP";

    auto plan = kChannelPlan.find(c.width);
    if (plan == kChannelPlan.end()) return "--width must be 20, 40, 80 or 160";
    if (c.channels == 0 || c.channels > plan->second.size()) {
        err << "--channels must be 1.." << plan->second.size() << " at " << c.width << " MHz";
        return err.str();
    }
    if (c.apAntennas < 1 || c.apAntennas > 4 || c.staAntennas < 1 || c.staAntennas > 4)
        return "--apAntennas and --staAntennas must be 1..4";
    if (c.rateControl != "minstrel" && c.rateControl != "thompson" && c.rateControl != "ideal" &&
        c.rateControl != "constant")
        return "--rateControl must be ideal, minstrel, thompson or constant";
    // ns-3's Thompson sampling does not limit the stream count to what the peer
    // supports: an AP with more antennas than its clients picks too many streams.
    if (c.rateControl == "thompson" && c.apAntennas != c.staAntennas)
        return "--rateControl=thompson needs --apAntennas equal to --staAntennas";
    if (c.rateControl == "constant") {
        const uint32_t maxMcs = c.isAx ? 11 : 9;
        char* end = nullptr;
        long v = std::strtol(c.mcs.c_str(), &end, 10);
        if (c.mcs.empty() || *end != '\0' || v < 0 || v > static_cast<long>(maxMcs)) {
            err << "--mcs must be 0.." << maxMcs;
            return err.str();
        }
        c.mcsValue = static_cast<uint32_t>(v);
        if (c.isAx && c.wifi5ClientShare > 0 && c.mcsValue > 9)
            return "--mcs above 9 is not possible with Wi-Fi 5 clients";
        if ((!c.isAx || c.wifi5ClientShare > 0) &&
            !VhtPhy::IsCombinationAllowed(c.mcsValue, MHz_u(c.width), c.staAntennas))
            return "this VHT MCS is not allowed at this width and stream count";
    } else {
        c.mcs = "";
    }
    if (c.gi == "auto") c.giNs = c.isAx ? 800 : 400;
    else c.giNs = static_cast<uint32_t>(std::strtoul(c.gi.c_str(), nullptr, 10));
    if (c.isAx && c.giNs != 800 && c.giNs != 1600 && c.giNs != 3200)
        return "--gi must be auto, 800, 1600 or 3200 for 802.11ax";
    if (!c.isAx && c.giNs != 400 && c.giNs != 800)
        return "--gi must be auto, 400 or 800 for 802.11ac";
    c.gi = std::to_string(c.giNs);
    if (c.shadowing < 0) return "--shadowing must be >= 0";

    if (!c.isAx) {
        c.ofdma = false;
        c.obssPd = 0;
        c.wifi5ClientShare = 0;
        c.muEdcaTimer = 0;
    } else {
        if (c.ofdma && c.muStas == 0) return "--muStas must be > 0";
        if (c.muEdcaTimer < 0 || c.muEdcaTimer > 255 * 8.192)
            return "--muEdcaTimer must be 0..2088.96 ms";
        if (!c.ofdma) c.muEdcaTimer = 0;
        if (c.obssPd != 0 && (c.obssPd < -82 || c.obssPd > -62))
            return "--obssPd must be -82..-62 dBm, or 0 for off";
        if (c.wifi5ClientShare < 0 || c.wifi5ClientShare > 1)
            return "--wifi5ClientShare must be 0..1";
    }

    for (double s : {c.webShare, c.streamShare, c.callShare, c.bulkShare})
        if (s < 0) return "traffic shares must be >= 0";
    if (c.webShare + c.streamShare + c.callShare + c.bulkShare > 1.0 + 1e-9)
        return "--webShare + --streamShare + --callShare + --bulkShare must be <= 1";
    if (c.streamMbps <= 0 || c.callMbps <= 0) return "--streamMbps and --callMbps must be > 0";
    if (c.pingInterval <= 0) return "--pingInterval must be > 0";
    if (c.pingSize < 16) return "--pingSize must be >= 16";
    if ((c.warmup + c.duration + c.drain + 1) / c.pingInterval > 65000)
        return "too many pings per probe (more than 65000); raise --pingInterval";
    if (c.pingTarget != "gateway" && c.pingTarget != "server")
        return "--pingTarget must be gateway or server";
    if (c.wanDelay < 0) return "--wanDelay must be >= 0";
    if (c.warmup < 0 || c.drain < 0) return "--warmup and --drain must be >= 0";
    if (c.duration <= 0) return "--duration must be > 0";
    if (c.assocTimeout <= 0) return "--assocTimeout must be > 0";
    if (c.output.empty()) return "--output must not be empty";
    return "";
}

// ------------------------------------------------------------------ CSV schema

const std::vector<std::string> kCsvColumns = {
    // configuration (everything before "run")
    "standard", "roomX", "roomY", "stacksShare", "shelfLoss", "apsX", "apsY", "students",
    "devices", "probes", "width", "channels", "apTxPower", "staTxPower", "apAntennas",
    "staAntennas", "rateControl", "mcs", "gi", "shadowing", "ofdma", "muStas", "ulOfdma",
    "muEdcaTimer", "obssPd", "wifi5ClientShare", "webShare", "streamShare", "callShare",
    "bulkShare", "streamMbps", "callMbps", "pingInterval", "pingSize", "pingTarget",
    "wanDelay", "warmup", "duration", "drain", "run",
    // results
    "assocTime", "nWeb", "nStream", "nCall", "nBulk", "nIdle", "coChannelAps",
    "pingsSent", "pingsReceived", "pingLossPct", "pingP50", "pingP95", "pingP99", "pingMean",
    "pingMax", "callPktsSent", "callLossPct", "callLatePct", "callDelayP50", "callDelayP95",
    "callDelayP99", "callJitter", "webPages", "webLoadMean", "webLoadP50", "webLoadP95",
    "streamDemandMbps", "streamRxMbps", "streamPct", "bulkRxMbps", "ppduTotal", "ppduDlMu",
    "ppduUlMu", "wallSeconds"};

// ------------------------------------------------------------- propagation model

// Deterministic standard normal value for an unordered pair of nodes, so that the
// same link has the same shadowing in every simulation with the same run number
// (Wi-Fi 5 and Wi-Fi 6 runs see the same room), independent of event order.
double
PairNormal(uint32_t a, uint32_t b, uint32_t run)
{
    auto mix = [](uint64_t x) {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31);
    };
    const uint64_t lo = std::min(a, b), hi = std::max(a, b);
    const uint64_t h1 = mix((lo << 32) ^ hi ^ (static_cast<uint64_t>(run) << 48));
    const uint64_t h2 = mix(h1);
    const double u1 = (static_cast<double>(h1 >> 11) + 0.5) / 9007199254740992.0;
    const double u2 = static_cast<double>(h2 >> 11) / 9007199254740992.0;
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * M_PI * u2);
}

struct Segment
{
    double x0, y0, x1, y1;
};

// TGax enterprise (scenario 2) path loss, IEEE 802.11-14/0980r16:
//   PL(d) = 40.05 + 20 log10(fc/2.4) + 20 log10(min(d, 10))
//           + (d > 10) * 35 log10(d / 10) + 7 * W           (d in m, fc in GHz)
// with W the number of walls crossed; here each shelf row between the two ends
// (below shelf height) counts as one, with --shelfLoss dB. Plus log-normal
// shadowing per link.
class LibraryLossModel : public PropagationLossModel
{
  public:
    static TypeId GetTypeId()
    {
        static TypeId tid = TypeId("ns3::BtLibraryLossModel")
                                .SetParent<PropagationLossModel>()
                                .SetGroupName("Propagation")
                                .AddConstructor<LibraryLossModel>();
        return tid;
    }

    void Configure(double fcGhz, double sigmaDb, double shelfLossDb, double shelfHeight,
                   std::vector<Segment> shelves, uint32_t run)
    {
        m_fcTerm = 20.0 * std::log10(fcGhz / 2.4);
        m_sigma = sigmaDb;
        m_shelfLoss = shelfLossDb;
        m_shelfHeight = shelfHeight;
        m_shelves = std::move(shelves);
        m_run = run;
    }

    uint32_t ShelvesCrossed(const Vector& a, const Vector& b) const
    {
        uint32_t n = 0;
        for (const auto& s : m_shelves) {
            // 2D segment intersection a-b with the shelf line.
            const double dx = b.x - a.x, dy = b.y - a.y;
            const double ex = s.x1 - s.x0, ey = s.y1 - s.y0;
            const double den = dx * ey - dy * ex;
            if (std::abs(den) < 1e-12) continue;
            const double t = ((s.x0 - a.x) * ey - (s.y0 - a.y) * ex) / den;
            const double u = ((s.x0 - a.x) * dy - (s.y0 - a.y) * dx) / den;
            if (t <= 0 || t >= 1 || u < 0 || u > 1) continue;
            const double z = a.z + t * (b.z - a.z); // ray height at the shelf
            if (z < m_shelfHeight) n++;
        }
        return n;
    }

    double PathLossDb(Ptr<MobilityModel> a, Ptr<MobilityModel> b) const
    {
        const Vector pa = a->GetPosition(), pb = b->GetPosition();
        const double d = std::max(1.0, CalculateDistance(pa, pb));
        const double dBp = 10.0;
        double pl = 40.05 + m_fcTerm + 20.0 * std::log10(std::min(d, dBp));
        if (d > dBp) pl += 35.0 * std::log10(d / dBp);
        pl += m_shelfLoss * ShelvesCrossed(pa, pb);
        if (m_sigma > 0) {
            const auto key = std::make_pair(a.operator->(), b.operator->());
            auto it = m_cache.find(key);
            double shadow;
            if (it != m_cache.end()) {
                shadow = it->second;
            } else {
                const uint32_t ida = a->GetObject<Node>()->GetId();
                const uint32_t idb = b->GetObject<Node>()->GetId();
                shadow = m_sigma * PairNormal(ida, idb, m_run);
                m_cache[key] = shadow;
                m_cache[std::make_pair(key.second, key.first)] = shadow;
            }
            pl += shadow;
        }
        return pl;
    }

  private:
    double DoCalcRxPower(double txPowerDbm, Ptr<MobilityModel> a,
                         Ptr<MobilityModel> b) const override
    {
        return txPowerDbm - PathLossDb(a, b);
    }

    int64_t DoAssignStreams(int64_t) override { return 0; }

    double m_fcTerm = 0;
    double m_sigma = 0;
    double m_shelfLoss = 0;
    double m_shelfHeight = 0;
    std::vector<Segment> m_shelves;
    uint32_t m_run = 1;
    mutable std::map<std::pair<const MobilityModel*, const MobilityModel*>, double> m_cache;
};

// ------------------------------------------------------------------ run state

enum class Profile
{
    Web,
    Stream,
    Call,
    Bulk,
    Idle,
    Probe
};

struct Device
{
    Profile profile = Profile::Idle;
    uint32_t ap = 0;
    bool wifi5Only = false;
    Vector pos;
};

struct CallFlow
{
    std::set<uint32_t> counted; // sequence numbers sent in the window
    double lastDelay = -1;
};

struct State
{
    SimConfig cfg;
    NodeContainer apNodes, devNodes, gateway, server;
    std::vector<Device> devs;
    std::vector<uint16_t> apChannel;
    std::vector<Ipv4Address> devAddr;
    Ipv4Address gatewayAddr, serverAddr;
    Ptr<UniformRandomVariable> jitter;
    uint32_t coChannelAps = 0;

    std::set<uint32_t> associated;
    bool started = false;
    int exitCode = 0;
    double assocTime = -1, windowStart = -1, windowEnd = -1;

    std::set<uint64_t> countedPings;
    uint64_t pingsSent = 0;
    std::vector<double> rtts;

    std::vector<CallFlow> calls;
    uint64_t callSent = 0;
    uint64_t callLate = 0;
    std::vector<double> callDelays;
    std::vector<double> callIpdv;

    std::vector<double> pageLoads;

    std::vector<Ptr<PacketSink>> streamSinks, bulkSinks;
    uint64_t streamRxStart = 0, bulkRxStart = 0, streamRxWindow = 0, bulkRxWindow = 0;

    uint64_t ppduTotal = 0, ppduDlMu = 0, ppduUlMu = 0;
};

State g;

bool
InWindow()
{
    const double now = Simulator::Now().GetSeconds();
    return g.windowStart >= 0 && now >= g.windowStart && now < g.windowEnd;
}

// ------------------------------------------------------------------ trace sinks

void
OnPingTx(std::string context, uint16_t seq, Ptr<Packet>)
{
    if (!InWindow()) return;
    g.countedPings.insert((static_cast<uint64_t>(bt::NodeIdFromContext(context)) << 16) | seq);
    g.pingsSent++;
}

void
OnPingRtt(std::string context, uint16_t seq, Time rtt)
{
    const uint64_t key = (static_cast<uint64_t>(bt::NodeIdFromContext(context)) << 16) | seq;
    if (g.countedPings.count(key)) g.rtts.push_back(rtt.GetNanoSeconds() / 1e6);
}

void
OnCallTx(uint32_t flow, Ptr<const Packet>, const Address&, const Address&,
         const SeqTsSizeHeader& h)
{
    if (!InWindow()) return;
    g.calls[flow].counted.insert(h.GetSeq());
    g.callSent++;
}

void
OnCallRx(uint32_t flow, Ptr<const Packet>, const Address&, const Address&,
         const SeqTsSizeHeader& h)
{
    CallFlow& f = g.calls[flow];
    if (!f.counted.count(h.GetSeq())) return;
    const double delay = (Simulator::Now() - h.GetTs()).GetNanoSeconds() / 1e6;
    g.callDelays.push_back(delay);
    if (delay > 150.0) g.callLate++; // ITU-T G.114 one-way limit for interactive use
    if (f.lastDelay >= 0) g.callIpdv.push_back(std::abs(delay - f.lastDelay));
    f.lastDelay = delay;
}

void
OnPage(Ptr<const ThreeGppHttpClient>, const Time& loadTime, uint32_t, uint32_t)
{
    if (InWindow()) g.pageLoads.push_back(loadTime.GetNanoSeconds() / 1e6);
}

void
OnPhyTx(std::string, WifiConstPsduMap, WifiTxVector txVector, double)
{
    if (!InWindow()) return;
    g.ppduTotal++;
    if (txVector.IsDlMu()) g.ppduDlMu++;
    if (txVector.IsUlMu()) g.ppduUlMu++;
}

uint64_t
TotalRx(const std::vector<Ptr<PacketSink>>& sinks)
{
    uint64_t t = 0;
    for (const auto& s : sinks) t += s->GetTotalRx();
    return t;
}

void
OnWindowStart()
{
    g.streamRxStart = TotalRx(g.streamSinks);
    g.bulkRxStart = TotalRx(g.bulkSinks);
}

void
OnWindowEnd()
{
    g.streamRxWindow = TotalRx(g.streamSinks) - g.streamRxStart;
    g.bulkRxWindow = TotalRx(g.bulkSinks) - g.bulkRxStart;
}

// ------------------------------------------------------------------ traffic

void
StartApp(ApplicationContainer apps, double maxDelay, double stopAt)
{
    const double now = Simulator::Now().GetSeconds();
    apps.Start(Seconds(g.jitter->GetValue(0.0, maxDelay)));
    apps.Stop(Seconds(stopAt - now));
}

void
InstallTraffic(double stopAt)
{
    const SimConfig& c = g.cfg;
    Ptr<Node> server = g.server.Get(0);
    const uint16_t httpPort = 80;
    const uint32_t callPkt = 1200;
    uint16_t nextPort = 20000;

    // Web: 3GPP HTTP model (TR 25.892 / IEEE 802.16m EMD): pages with a main
    // object and embedded objects, exponential reading time (mean 30 s).
    ThreeGppHttpServerHelper httpServer(InetSocketAddress(Ipv4Address::GetAny(), httpPort));
    ApplicationContainer srv = httpServer.Install(server);
    srv.Start(Seconds(0));

    for (uint32_t i = 0; i < g.devs.size(); ++i) {
        Ptr<Node> dev = g.devNodes.Get(i);
        const Ipv4Address addr = g.devAddr[i];
        switch (g.devs[i].profile) {
        case Profile::Web: {
            ThreeGppHttpClientHelper client(InetSocketAddress(g.serverAddr, httpPort));
            StartApp(client.Install(dev), 5.0, stopAt);
            break;
        }
        case Profile::Stream: {
            // Adaptive streaming players fetch one segment (here 4 s of video) at a
            // time as fast as the network allows, then wait. Modelled as TCP on/off:
            // bursts at 4x the video bitrate for 1 s of every 4 s.
            const uint16_t port = nextPort++;
            PacketSinkHelper sink("ns3::TcpSocketFactory",
                                  InetSocketAddress(Ipv4Address::GetAny(), port));
            ApplicationContainer s = sink.Install(dev);
            s.Start(Seconds(0));
            g.streamSinks.push_back(DynamicCast<PacketSink>(s.Get(0)));
            OnOffHelper onoff("ns3::TcpSocketFactory", InetSocketAddress(addr, port));
            onoff.SetAttribute("DataRate",
                               DataRateValue(DataRate(static_cast<uint64_t>(4 * c.streamMbps * 1e6))));
            onoff.SetAttribute("PacketSize", UintegerValue(1448));
            onoff.SetAttribute("OnTime", StringValue("ns3::ConstantRandomVariable[Constant=1.0]"));
            onoff.SetAttribute("OffTime", StringValue("ns3::ConstantRandomVariable[Constant=3.0]"));
            StartApp(onoff.Install(server), 4.0, stopAt);
            break;
        }
        case Profile::Call: {
            // Video call: constant-rate UDP both ways, 1200-byte packets with a
            // sequence number and send timestamp (one-way delay and loss).
            for (int dir = 0; dir < 2; ++dir) {
                const bool up = dir == 0;
                const uint16_t port = nextPort++;
                const uint32_t flow = g.calls.size();
                g.calls.emplace_back();
                PacketSinkHelper sink("ns3::UdpSocketFactory",
                                      InetSocketAddress(Ipv4Address::GetAny(), port));
                sink.SetAttribute("EnableSeqTsSizeHeader", BooleanValue(true));
                ApplicationContainer s = sink.Install(up ? server : dev);
                s.Start(Seconds(0));
                s.Get(0)->TraceConnectWithoutContext("RxWithSeqTsSize",
                                                     MakeBoundCallback(&OnCallRx, flow));
                OnOffHelper onoff("ns3::UdpSocketFactory",
                                  InetSocketAddress(up ? g.serverAddr : addr, port));
                onoff.SetConstantRate(DataRate(static_cast<uint64_t>(c.callMbps * 1e6)), callPkt);
                onoff.SetAttribute("EnableSeqTsSizeHeader", BooleanValue(true));
                ApplicationContainer a = onoff.Install(up ? dev : server);
                a.Get(0)->TraceConnectWithoutContext("TxWithSeqTsSize",
                                                     MakeBoundCallback(&OnCallTx, flow));
                StartApp(a, 0.1, stopAt);
            }
            break;
        }
        case Profile::Bulk: {
            // A large download (course videos, software, cloud sync): one TCP flow
            // as fast as it can go.
            const uint16_t port = nextPort++;
            PacketSinkHelper sink("ns3::TcpSocketFactory",
                                  InetSocketAddress(Ipv4Address::GetAny(), port));
            ApplicationContainer s = sink.Install(dev);
            s.Start(Seconds(0));
            g.bulkSinks.push_back(DynamicCast<PacketSink>(s.Get(0)));
            BulkSendHelper bulk("ns3::TcpSocketFactory", InetSocketAddress(addr, port));
            bulk.SetAttribute("MaxBytes", UintegerValue(0));
            StartApp(bulk.Install(server), 2.0, stopAt);
            break;
        }
        case Profile::Probe: {
            PingHelper ping(c.pingTarget == "server" ? g.serverAddr : g.gatewayAddr);
            ping.SetAttribute("Interval", TimeValue(Seconds(c.pingInterval)));
            ping.SetAttribute("Size", UintegerValue(c.pingSize));
            ping.SetAttribute("VerboseMode", EnumValue(Ping::VerboseMode::SILENT));
            StartApp(ping.Install(dev), c.pingInterval, stopAt);
            break;
        }
        case Profile::Idle:
            break;
        }
    }
    // FailSafe: a profile may have no devices (e.g. --webShare=0).
    Config::ConnectFailSafe("/NodeList/*/ApplicationList/*/$ns3::Ping/Tx",
                            MakeCallback(&OnPingTx));
    Config::ConnectFailSafe("/NodeList/*/ApplicationList/*/$ns3::Ping/Rtt",
                            MakeCallback(&OnPingRtt));
    Config::ConnectWithoutContextFailSafe(
        "/NodeList/*/ApplicationList/*/$ns3::ThreeGppHttpClient/RxPage", MakeCallback(&OnPage));
}

void
OnAllAssociated()
{
    const SimConfig& c = g.cfg;
    const double now = Simulator::Now().GetSeconds();
    g.assocTime = now;
    g.windowStart = now + c.warmup;
    g.windowEnd = g.windowStart + c.duration;
    const double stopAt = g.windowEnd + c.drain;
    std::cout << "All " << g.devs.size() << " devices associated at t=" << std::fixed
              << std::setprecision(3) << now << " s; measuring " << g.windowStart << "-"
              << g.windowEnd << " s" << std::endl;
    InstallTraffic(stopAt);
    Simulator::Schedule(Seconds(g.windowStart - now), &OnWindowStart);
    Simulator::Schedule(Seconds(g.windowEnd - now), &OnWindowEnd);
    Simulator::Stop(Seconds(stopAt - now));
}

void
OnAssoc(std::string context, Mac48Address)
{
    g.associated.insert(bt::NodeIdFromContext(context));
    if (!g.started && g.associated.size() >= g.devs.size()) {
        g.started = true;
        Simulator::ScheduleNow(&OnAllAssociated);
    }
}

void
OnAssocTimeout()
{
    if (g.started) return;
    std::cerr << "error: only " << g.associated.size() << " of " << g.devs.size()
              << " devices associated within " << g.cfg.assocTimeout
              << " s (raise --assocTimeout)\n";
    g.exitCode = 3;
    Simulator::Stop();
}

// ------------------------------------------------------------------ report

void
Report(double wallSeconds)
{
    const SimConfig& c = g.cfg;
    std::map<Profile, uint32_t> counts;
    for (const auto& d : g.devs) counts[d.profile]++;

    std::vector<double> rtts = g.rtts, delays = g.callDelays, pages = g.pageLoads;
    std::sort(rtts.begin(), rtts.end());
    std::sort(delays.begin(), delays.end());
    std::sort(pages.begin(), pages.end());
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double pingLoss =
        g.pingsSent ? 100.0 * (g.pingsSent - rtts.size()) / static_cast<double>(g.pingsSent) : nan;
    const double callLoss =
        g.callSent ? 100.0 * (g.callSent - delays.size()) / static_cast<double>(g.callSent) : nan;
    const double callLate = g.callSent ? 100.0 * g.callLate / static_cast<double>(g.callSent) : nan;
    const double streamDemand = counts[Profile::Stream] * c.streamMbps;
    const double streamRx = g.streamRxWindow * 8.0 / c.duration / 1e6;
    const double bulkRx = counts[Profile::Bulk] ? g.bulkRxWindow * 8.0 / c.duration / 1e6 : nan;

    std::cout << std::fixed << std::setprecision(2) << "\nPing (" << counts[Profile::Probe]
              << " probes -> " << c.pingTarget << "): " << g.pingsSent << " sent, loss "
              << Num(pingLoss, 2) << " %, RTT ms p50 " << Num(bt::Percentile(rtts, 50), 2)
              << " p95 " << Num(bt::Percentile(rtts, 95), 2) << " p99 "
              << Num(bt::Percentile(rtts, 99), 2) << "\n"
              << "Video calls (" << counts[Profile::Call] << "): loss " << Num(callLoss, 2)
              << " %, late (>150 ms) " << Num(callLate, 2) << " %, one-way delay ms p50 "
              << Num(bt::Percentile(delays, 50), 2) << " p95 " << Num(bt::Percentile(delays, 95), 2)
              << " p99 " << Num(bt::Percentile(delays, 99), 2) << ", jitter "
              << Num(bt::Mean(g.callIpdv), 2) << " ms\n"
              << "Web (" << counts[Profile::Web] << "): " << pages.size()
              << " pages, load time ms p50 " << Num(bt::Percentile(pages, 50), 1) << " p95 "
              << Num(bt::Percentile(pages, 95), 1) << "\n"
              << "Streaming (" << counts[Profile::Stream] << "): " << Num(streamRx, 2) << " of "
              << Num(streamDemand, 2) << " Mbit/s\n"
              << "Downloads (" << counts[Profile::Bulk] << "): " << Num(bulkRx, 2)
              << " Mbit/s total\n"
              << "PPDUs in window: " << g.ppduTotal << " (DL OFDMA " << g.ppduDlMu
              << ", UL OFDMA " << g.ppduUlMu << ")\n";

    auto b = [](bool v) { return std::string(v ? "true" : "false"); };
    std::ostringstream r;
    r << c.standard << "," << Num(c.roomX, 1) << "," << Num(c.roomY, 1) << ","
      << Num(c.stacksShare, 2) << "," << Num(c.shelfLoss, 1) << "," << c.apsX << "," << c.apsY
      << "," << c.students << "," << c.numDevices << "," << c.probes << "," << c.width << ","
      << c.channels << "," << Num(c.apTxPower, 1) << "," << Num(c.staTxPower, 1) << ","
      << c.apAntennas << "," << c.staAntennas << "," << c.rateControl << "," << c.mcs << ","
      << c.gi << "," << Num(c.shadowing, 1) << "," << (c.isAx ? b(c.ofdma) : "") << ","
      << (c.ofdma ? std::to_string(c.muStas) : "") << "," << (c.ofdma ? b(c.ulOfdma) : "")
      << "," << (c.ofdma ? Num(c.muEdcaTimer, 3) : "") << ","
      << (c.isAx ? (c.obssPd != 0 ? Num(c.obssPd, 1) : "off") : "") << ","
      << (c.isAx ? Num(c.wifi5ClientShare, 2) : "") << "," << Num(c.webShare, 3) << ","
      << Num(c.streamShare, 3) << "," << Num(c.callShare, 3) << "," << Num(c.bulkShare, 3)
      << "," << Num(c.streamMbps, 2) << "," << Num(c.callMbps, 2) << ","
      << Num(c.pingInterval, 4) << "," << c.pingSize << "," << c.pingTarget << ","
      << Num(c.wanDelay, 2) << "," << Num(c.warmup, 2) << "," << Num(c.duration, 2) << ","
      << Num(c.drain, 2) << "," << c.run << ","
      // results
      << Num(g.assocTime, 4) << "," << counts[Profile::Web] << "," << counts[Profile::Stream]
      << "," << counts[Profile::Call] << "," << counts[Profile::Bulk] << ","
      << counts[Profile::Idle] << "," << g.coChannelAps << "," << g.pingsSent << ","
      << rtts.size() << "," << Num(pingLoss) << "," << Num(bt::Percentile(rtts, 50)) << ","
      << Num(bt::Percentile(rtts, 95)) << "," << Num(bt::Percentile(rtts, 99)) << ","
      << Num(bt::Mean(rtts)) << "," << Num(rtts.empty() ? nan : rtts.back()) << ","
      << g.callSent << "," << Num(callLoss) << "," << Num(callLate) << ","
      << Num(bt::Percentile(delays, 50)) << "," << Num(bt::Percentile(delays, 95)) << ","
      << Num(bt::Percentile(delays, 99)) << "," << Num(bt::Mean(g.callIpdv)) << ","
      << pages.size() << "," << Num(bt::Mean(pages), 2) << ","
      << Num(bt::Percentile(pages, 50), 2) << "," << Num(bt::Percentile(pages, 95), 2) << ","
      << Num(streamDemand) << "," << Num(streamRx) << ","
      << Num(streamDemand > 0 ? 100.0 * streamRx / streamDemand : nan, 2) << ","
      << Num(bulkRx) << "," << g.ppduTotal << "," << g.ppduDlMu << "," << g.ppduUlMu << ","
      << Num(wallSeconds, 1);

    std::ofstream out(c.output, std::ios::app);
    out << r.str() << "\n";
    std::cout << "Row appended to " << c.output << "\n";
}

// ------------------------------------------------------------------ setup

// Places APs, shelves, students and probes; picks each device's profile.
// Uses its own random stream so the room is identical for both standards.
std::vector<Segment>
BuildRoom(std::vector<Vector>& apPos)
{
    SimConfig& c = g.cfg;
    auto rng = CreateObject<UniformRandomVariable>();
    rng->SetStream(1);

    for (uint32_t j = 0; j < c.apsY; ++j)
        for (uint32_t i = 0; i < c.apsX; ++i)
            apPos.emplace_back((i + 0.5) * c.roomX / c.apsX, (j + 0.5) * c.roomY / c.apsY,
                               c.apHeight);

    // Shelf rows run across the room (parallel to y) in the stacks, with a 2 m
    // cross aisle at each end.
    const double stacksX0 = c.roomX * (1.0 - c.stacksShare);
    std::vector<Segment> shelves;
    const uint32_t rows = static_cast<uint32_t>(std::floor((c.roomX - stacksX0) / c.shelfSpacing));
    for (uint32_t k = 0; k < rows; ++k) {
        const double x = stacksX0 + (k + 0.5) * c.shelfSpacing;
        shelves.push_back({x, 2.0, x, c.roomY - 2.0});
    }

    auto seat = [&](bool inStacks) {
        if (inStacks && rows >= 2) {
            // Standing in an aisle between two shelf rows, phone or laptop in hand.
            const uint32_t aisle = static_cast<uint32_t>(rng->GetInteger(0, rows - 2));
            const double x = stacksX0 + (aisle + 1.0) * c.shelfSpacing;
            return Vector(x, rng->GetValue(2.0, c.roomY - 2.0), 1.2);
        }
        // Seated at a desk in the reading hall.
        return Vector(rng->GetValue(0.5, std::max(1.0, stacksX0 - 0.5)),
                      rng->GetValue(0.5, c.roomY - 0.5), 0.8);
    };

    auto pickProfile = [&]() {
        const double u = rng->GetValue(0.0, 1.0);
        double acc = c.webShare;
        if (u < acc) return Profile::Web;
        if (u < (acc += c.streamShare)) return Profile::Stream;
        if (u < (acc += c.callShare)) return Profile::Call;
        if (u < (acc += c.bulkShare)) return Profile::Bulk;
        return Profile::Idle;
    };

    // Students: the first device at the student's seat, any extra device within
    // 30 cm of it. A fractional devicesPerStudent gives some students two devices.
    uint32_t placed = 0;
    for (uint32_t s = 0; s < c.students && placed < c.numDevices; ++s) {
        const Vector base = seat(rng->GetValue(0.0, 1.0) < c.stacksStudentShare);
        const uint32_t left = c.numDevices - placed;
        const uint32_t studentsLeft = c.students - s;
        uint32_t n = left / studentsLeft + (rng->GetValue(0.0, 1.0) <
                                            double(left % studentsLeft) / studentsLeft ? 1 : 0);
        n = std::max<uint32_t>(1, std::min(n, left));
        for (uint32_t k = 0; k < n; ++k) {
            Device d;
            d.pos = k == 0 ? base
                           : Vector(base.x + rng->GetValue(-0.3, 0.3),
                                    base.y + rng->GetValue(-0.3, 0.3), base.z);
            d.profile = pickProfile();
            d.wifi5Only = rng->GetValue(0.0, 1.0) < c.wifi5ClientShare;
            g.devs.push_back(d);
        }
        placed += n;
    }
    c.numDevices = placed;
    // Probes: monitoring sensors at random desks; always the network's own standard.
    for (uint32_t p = 0; p < c.probes; ++p) {
        Device d;
        d.pos = seat(false);
        d.profile = Profile::Probe;
        g.devs.push_back(d);
    }
    return shelves;
}

// Greedy channel plan: each AP takes the channel whose nearest co-channel AP is
// farthest away (ties: lowest index), like a simple RRM.
void
PlanChannels(const std::vector<Vector>& apPos)
{
    const auto& list = kChannelPlan.at(g.cfg.width);
    std::vector<int> idx(apPos.size(), -1);
    for (size_t a = 0; a < apPos.size(); ++a) {
        double best = -1;
        for (uint32_t ch = 0; ch < g.cfg.channels; ++ch) {
            double nearest = 1e9;
            for (size_t o = 0; o < a; ++o)
                if (idx[o] == static_cast<int>(ch))
                    nearest = std::min(nearest, CalculateDistance(apPos[a], apPos[o]));
            if (nearest > best + 1e-9) {
                best = nearest;
                idx[a] = ch;
            }
        }
        g.apChannel.push_back(list[idx[a]]);
    }
    for (size_t a = 0; a < apPos.size(); ++a)
        for (size_t o = 0; o < apPos.size(); ++o)
            if (o != a && g.apChannel[o] == g.apChannel[a]) {
                g.coChannelAps++;
                break;
            }
}

void
SetRateManager(WifiHelper& wifi, bool ax)
{
    const SimConfig& c = g.cfg;
    if (c.rateControl == "minstrel") {
        wifi.SetRemoteStationManager("ns3::MinstrelHtWifiManager");
    } else if (c.rateControl == "thompson") {
        wifi.SetRemoteStationManager("ns3::ThompsonSamplingWifiManager");
    } else if (c.rateControl == "ideal") {
        wifi.SetRemoteStationManager("ns3::IdealWifiManager");
    } else {
        const uint64_t ref = ax ? HePhy::GetNonHtReferenceRate(c.mcsValue)
                                : VhtPhy::GetNonHtReferenceRate(c.mcsValue);
        wifi.SetRemoteStationManager(
            "ns3::ConstantRateWifiManager", "DataMode",
            StringValue((ax ? "HeMcs" : "VhtMcs") + std::to_string(c.mcsValue)), "ControlMode",
            StringValue("OfdmRate" + std::to_string(ref / 1000000) + "Mbps"));
    }
}

} // namespace

// ------------------------------------------------------------------ main

int
main(int argc, char* argv[])
{
    const auto wallStart = std::chrono::steady_clock::now();
    SimConfig& c = g.cfg;

    CommandLine cmd(__FILE__);
    cmd.Usage("Wi-Fi 5 vs Wi-Fi 6 in a busy university library (multi-AP, mixed traffic).");
    cmd.AddValue("standard", "ac (Wi-Fi 5) or ax (Wi-Fi 6)", c.standard);
    cmd.AddValue("roomX", "Floor length in m (book stacks at the far end)", c.roomX);
    cmd.AddValue("roomY", "Floor width in m", c.roomY);
    cmd.AddValue("stacksShare", "Share of the floor length used by book stacks", c.stacksShare);
    cmd.AddValue("shelfSpacing", "Distance between shelf rows in m", c.shelfSpacing);
    cmd.AddValue("shelfHeight", "Shelf height in m", c.shelfHeight);
    cmd.AddValue("shelfLoss", "Loss per shelf row crossed in dB", c.shelfLoss);
    cmd.AddValue("apsX", "APs along the length", c.apsX);
    cmd.AddValue("apsY", "APs along the width", c.apsY);
    cmd.AddValue("apHeight", "AP mounting height in m", c.apHeight);
    cmd.AddValue("students", "Students present", c.students);
    cmd.AddValue("devicesPerStudent", "Wi-Fi devices per student (1..3, fractional ok)",
                 c.devicesPerStudent);
    cmd.AddValue("stacksStudentShare", "Share of students standing in the stacks",
                 c.stacksStudentShare);
    cmd.AddValue("probes", "Ping probe devices (0 = 2 per AP)", c.probes);
    cmd.AddValue("width", "Channel width in MHz: 20, 40, 80, 160", c.width);
    cmd.AddValue("channels", "Distinct non-DFS channels in the plan", c.channels);
    cmd.AddValue("apTxPower", "AP transmit power in dBm", c.apTxPower);
    cmd.AddValue("staTxPower", "Client transmit power in dBm", c.staTxPower);
    cmd.AddValue("apAntennas", "AP antennas = spatial streams (1-4)", c.apAntennas);
    cmd.AddValue("staAntennas", "Client antennas = spatial streams (1-4)", c.staAntennas);
    cmd.AddValue("rateControl", "ideal (best rate for the measured SNR), thompson (Thompson sampling; needs equal antennas), minstrel (Minstrel-HT; under-performs for ax in ns-3), constant (--mcs)",
                 c.rateControl);
    cmd.AddValue("mcs", "MCS with --rateControl=constant", c.mcs);
    cmd.AddValue("gi", "Guard interval in ns, or auto (ac 400, ax 800)", c.gi);
    cmd.AddValue("shadowing", "Log-normal shadowing std dev in dB (0 = off)", c.shadowing);
    cmd.AddValue("ofdma", "ax: OFDMA (AP multi-user scheduler)", c.ofdma);
    cmd.AddValue("muStas", "ax: max clients per OFDMA transmission", c.muStas);
    cmd.AddValue("ulOfdma", "ax: trigger-based UL OFDMA", c.ulOfdma);
    cmd.AddValue("muEdcaTimer", "ax: MU EDCA timer in ms (0 = off)", c.muEdcaTimer);
    cmd.AddValue("obssPd", "ax: OBSS-PD level in dBm (-82..-62) with BSS colouring; 0 = off",
                 c.obssPd);
    cmd.AddValue("wifi5ClientShare", "ax: share of devices that only support Wi-Fi 5",
                 c.wifi5ClientShare);
    cmd.AddValue("webShare", "Share of devices browsing the web", c.webShare);
    cmd.AddValue("streamShare", "Share of devices streaming video", c.streamShare);
    cmd.AddValue("callShare", "Share of devices in a video call", c.callShare);
    cmd.AddValue("bulkShare", "Share of devices downloading a large file", c.bulkShare);
    cmd.AddValue("streamMbps", "Average video bitrate in Mbit/s", c.streamMbps);
    cmd.AddValue("callMbps", "Video call rate per direction in Mbit/s", c.callMbps);
    cmd.AddValue("pingInterval", "Probe ping interval in s", c.pingInterval);
    cmd.AddValue("pingSize", "Probe ping payload in bytes", c.pingSize);
    cmd.AddValue("pingTarget", "gateway (local router) or server (across the WAN)",
                 c.pingTarget);
    cmd.AddValue("wanDelay", "One-way delay gateway <-> server in ms", c.wanDelay);
    cmd.AddValue("warmup", "Seconds of traffic before measuring", c.warmup);
    cmd.AddValue("duration", "Measurement window in s", c.duration);
    cmd.AddValue("drain", "Seconds after the window for late packets", c.drain);
    cmd.AddValue("assocTimeout", "Fail if not all devices associated by then (s)",
                 c.assocTimeout);
    cmd.AddValue("run", "RNG run number (independent replication; same room for ac and ax)",
                 c.run);
    cmd.AddValue("output", "CSV file to append the result row to", c.output);
    cmd.Parse(argc, argv);

    if (std::string e = Validate(c); !e.empty()) {
        std::cerr << "error: " << e << "\n";
        return 2;
    }
    if (std::string e = bt::PrepareCsv(c.output, bt::JoinColumns(kCsvColumns)); !e.empty()) {
        std::cerr << "error: " << e << "\n";
        return 2;
    }
    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(c.run);

    // TCP socket buffers as modern OSes auto-tune them (ns-3's default is 128 KB),
    // so a streaming segment fits in the sender's buffer instead of being dropped
    // by the application, and window size does not cap a download.
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(4 << 20));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(4 << 20));

    // --- Room, people, channel plan.
    std::vector<Vector> apPos;
    std::vector<Segment> shelves = BuildRoom(apPos);
    PlanChannels(apPos);
    const uint32_t nAps = apPos.size();

    std::cout << "Library " << c.roomX << " x " << c.roomY << " m, 802.11" << c.standard
              << ", " << nAps << " APs on " << c.channels << " x " << c.width << " MHz ("
              << g.coChannelAps << " with a co-channel neighbour), " << c.students
              << " students, " << c.numDevices << " devices + " << c.probes << " probes, run "
              << c.run << std::endl;

    g.apNodes.Create(nAps);
    g.devNodes.Create(g.devs.size());
    g.gateway.Create(1);
    g.server.Create(1);

    MobilityHelper mobility;
    mobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mobility.Install(g.apNodes);
    mobility.Install(g.devNodes);
    for (uint32_t a = 0; a < nAps; ++a)
        g.apNodes.Get(a)->GetObject<MobilityModel>()->SetPosition(apPos[a]);
    for (uint32_t i = 0; i < g.devs.size(); ++i)
        g.devNodes.Get(i)->GetObject<MobilityModel>()->SetPosition(g.devs[i].pos);

    // --- Radio medium: one spectrum channel object per 5 GHz channel in the plan,
    // all with the same propagation model. APs on the same channel (and their
    // clients) interfere with each other; leakage between adjacent channels is not
    // modelled. (With one shared medium ns-3.49's PHY aborts on overlapping
    // receptions from adjacent channels in large scenarios.)
    auto loss = CreateObject<LibraryLossModel>();
    loss->Configure(5.5, c.shadowing, c.shelfLoss, c.shelfHeight, shelves, c.run);
    std::map<uint16_t, Ptr<MultiModelSpectrumChannel>> media;
    for (uint16_t ch : g.apChannel) {
        if (media.count(ch)) continue;
        auto medium = CreateObject<MultiModelSpectrumChannel>();
        medium->AddPropagationLossModel(loss);
        medium->SetPropagationDelayModel(CreateObject<ConstantSpeedPropagationDelayModel>());
        media[ch] = medium;
    }

    // Each device joins the AP it receives most strongly.
    for (uint32_t i = 0; i < g.devs.size(); ++i) {
        double best = -1e9;
        for (uint32_t a = 0; a < nAps; ++a) {
            const double rx = loss->CalcRxPower(c.apTxPower,
                                                g.apNodes.Get(a)->GetObject<MobilityModel>(),
                                                g.devNodes.Get(i)->GetObject<MobilityModel>());
            if (rx > best) {
                best = rx;
                g.devs[i].ap = a;
            }
        }
    }

    // --- Wi-Fi.
    auto makeHelper = [&](bool ax) {
        WifiHelper w;
        w.SetStandard(ax ? WIFI_STANDARD_80211ax : WIFI_STANDARD_80211ac);
        SetRateManager(w, ax);
        if (ax) {
            w.ConfigHeOptions("GuardInterval", TimeValue(NanoSeconds(c.isAx ? c.giNs : 800)));
            if (c.obssPd != 0)
                w.SetObssPdAlgorithm("ns3::ConstantObssPdAlgorithm", "ObssPdLevel",
                                     DoubleValue(c.obssPd));
            if (c.ofdma && c.muEdcaTimer > 0) {
                const uint32_t units = static_cast<uint32_t>(std::ceil(c.muEdcaTimer / 8.192));
                const TimeValue timer(MicroSeconds(8192 * units));
                for (const std::string ac : {"Be", "Bk", "Vi", "Vo"})
                    w.ConfigHeOptions("Mu" + ac + "Aifsn", UintegerValue(0), "Mu" + ac + "CwMin",
                                      UintegerValue(127), "Mu" + ac + "CwMax",
                                      UintegerValue(2047), ac + "MuEdcaTimer", timer);
            }
        } else {
            // Wi-Fi 5 devices use the short guard interval when the network does.
            w.ConfigHtOptions("ShortGuardIntervalSupported",
                              BooleanValue(c.isAx || c.giNs == 400));
        }
        return w;
    };
    WifiHelper netWifi = makeHelper(c.isAx);
    WifiHelper wifi5Wifi = makeHelper(false);

    SpectrumWifiPhyHelper phy;

    Config::SetDefault("ns3::WifiDefaultAckManager::DlMuAckSequenceType",
                       EnumValue(WifiAcknowledgment::DL_MU_BAR_BA_SEQUENCE));

    std::vector<NetDeviceContainer> apDevs(nAps), bssDevs(nAps);
    std::vector<std::vector<uint32_t>> members(nAps);
    for (uint32_t i = 0; i < g.devs.size(); ++i) members[g.devs[i].ap].push_back(i);

    int64_t stream = 100;
    for (uint32_t a = 0; a < nAps; ++a) {
        const Ssid ssid("library-" + std::to_string(a));
        phy.SetChannel(media[g.apChannel[a]]);
        phy.Set("ChannelSettings", StringValue("{" + std::to_string(g.apChannel[a]) + ", " +
                                               std::to_string(c.width) + ", BAND_5GHZ, 0}"));

        WifiMacHelper mac;
        if (c.ofdma)
            mac.SetMultiUserScheduler("ns3::RrMultiUserScheduler", "EnableUlOfdma",
                                      BooleanValue(c.ulOfdma), "EnableBsrp",
                                      BooleanValue(c.ulOfdma), "NStations",
                                      UintegerValue(c.muStas));
        mac.SetType("ns3::ApWifiMac", "Ssid", SsidValue(ssid));
        phy.Set("TxPowerStart", DoubleValue(c.apTxPower));
        phy.Set("TxPowerEnd", DoubleValue(c.apTxPower));
        phy.Set("Antennas", UintegerValue(c.apAntennas));
        phy.Set("MaxSupportedTxSpatialStreams", UintegerValue(c.apAntennas));
        phy.Set("MaxSupportedRxSpatialStreams", UintegerValue(c.apAntennas));
        apDevs[a] = netWifi.Install(phy, mac, g.apNodes.Get(a));
        if (c.isAx && c.obssPd != 0)
            DynamicCast<WifiNetDevice>(apDevs[a].Get(0))
                ->GetHeConfiguration()
                ->SetAttribute("BssColor", UintegerValue(a % 63 + 1));

        WifiMacHelper staMac;
        // MaxMissedBeacons: never disassociate on missed beacons (static devices;
        // ns-3's beacon watchdog otherwise drops clients when many join at once).
        staMac.SetType("ns3::StaWifiMac", "Ssid", SsidValue(ssid), "ActiveProbing",
                       BooleanValue(false), "MaxMissedBeacons",
                       UintegerValue(std::numeric_limits<uint32_t>::max()));
        phy.Set("TxPowerStart", DoubleValue(c.staTxPower));
        phy.Set("TxPowerEnd", DoubleValue(c.staTxPower));
        phy.Set("Antennas", UintegerValue(c.staAntennas));
        phy.Set("MaxSupportedTxSpatialStreams", UintegerValue(c.staAntennas));
        phy.Set("MaxSupportedRxSpatialStreams", UintegerValue(c.staAntennas));
        for (uint32_t i : members[a]) {
            WifiHelper& w = g.devs[i].wifi5Only ? wifi5Wifi : netWifi;
            bssDevs[a].Add(w.Install(phy, staMac, g.devNodes.Get(i)));
        }
        stream += netWifi.AssignStreams(apDevs[a], stream);
        stream += netWifi.AssignStreams(bssDevs[a], stream);
    }

    // --- Wired network: AP -> gateway (1 Gbit/s access switch), gateway ->
    // server (10 Gbit/s campus uplink with --wanDelay).
    InternetStackHelper internet;
    internet.Install(g.apNodes);
    internet.Install(g.devNodes);
    internet.Install(g.gateway);
    internet.Install(g.server);

    PointToPointHelper lan;
    lan.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    lan.SetChannelAttribute("Delay", StringValue("50us"));
    PointToPointHelper wan;
    wan.SetDeviceAttribute("DataRate", StringValue("10Gbps"));
    wan.SetChannelAttribute("Delay", TimeValue(MicroSeconds(std::llround(c.wanDelay * 1000))));

    Ipv4AddressHelper ip;
    Ipv4StaticRoutingHelper routing;
    Ptr<Node> gw = g.gateway.Get(0);
    g.devAddr.resize(g.devs.size());

    NetDeviceContainer wanDevs = wan.Install(gw, g.server.Get(0));
    ip.SetBase("172.31.0.0", "255.255.255.252");
    Ipv4InterfaceContainer wanIf = ip.Assign(wanDevs);
    g.gatewayAddr = wanIf.GetAddress(0);
    g.serverAddr = wanIf.GetAddress(1);
    routing.GetStaticRouting(g.server.Get(0)->GetObject<Ipv4>())
        ->SetDefaultRoute(g.gatewayAddr, 1);

    for (uint32_t a = 0; a < nAps; ++a) {
        Ptr<Node> ap = g.apNodes.Get(a);
        // BSS subnet 10.<a+1>.0.0/16: AP .0.1, then its clients.
        std::ostringstream net;
        net << "10." << (a + 1) << ".0.0";
        ip.SetBase(net.str().c_str(), "255.255.0.0");
        const Ipv4Address apAddr = ip.Assign(apDevs[a]).GetAddress(0);
        Ipv4InterfaceContainer staIf = ip.Assign(bssDevs[a]);
        for (uint32_t k = 0; k < members[a].size(); ++k) {
            const uint32_t i = members[a][k];
            g.devAddr[i] = staIf.GetAddress(k);
            Ptr<Ipv4> v4 = g.devNodes.Get(i)->GetObject<Ipv4>();
            routing.GetStaticRouting(v4)->SetDefaultRoute(
                apAddr, v4->GetInterfaceForDevice(bssDevs[a].Get(k)));
        }
        // Uplink AP <-> gateway, 172.16.<a>.0/30.
        NetDeviceContainer link = lan.Install(ap, gw);
        std::ostringstream lnet;
        lnet << "172.16." << a << ".0";
        ip.SetBase(lnet.str().c_str(), "255.255.255.252");
        Ipv4InterfaceContainer linkIf = ip.Assign(link);
        Ptr<Ipv4> apV4 = ap->GetObject<Ipv4>();
        routing.GetStaticRouting(apV4)->SetDefaultRoute(
            linkIf.GetAddress(1), apV4->GetInterfaceForDevice(link.Get(0)));
        Ptr<Ipv4> gwV4 = gw->GetObject<Ipv4>();
        routing.GetStaticRouting(gwV4)->AddNetworkRouteTo(
            Ipv4Address(net.str().c_str()), Ipv4Mask("255.255.0.0"), linkIf.GetAddress(0),
            gwV4->GetInterfaceForDevice(link.Get(1)));
    }

    // Pre-filled ARP caches: avoids ARP storms when hundreds of devices start at once.
    NeighborCacheHelper neighborCache;
    neighborCache.PopulateNeighborCache();

    g.jitter = CreateObject<UniformRandomVariable>();
    g.jitter->SetStream(stream++);

    Config::Connect("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Mac/$ns3::StaWifiMac/Assoc",
                    MakeCallback(&OnAssoc));
    Config::Connect("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Phy/PhyTxPsduBegin",
                    MakeCallback(&OnPhyTx));
    Simulator::Schedule(Seconds(c.assocTimeout), &OnAssocTimeout);

    Simulator::Run();
    Simulator::Destroy();

    if (g.exitCode != 0) return g.exitCode;
    Report(std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart).count());
    return 0;
}
