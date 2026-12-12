/*
 * Wi-Fi 5 (802.11ac) vs Wi-Fi 6 (802.11ax) latency simulation for ns-3.49.
 *
 * One access point, N clients on a circle around it. Every client pings the AP
 * at a fixed interval; optional UDP background traffic loads the network. Ping
 * RTT and loss are measured over a fixed window that starts only after every
 * client has associated, and one CSV row with the full configuration and the
 * results is appended to --output.
 *
 * Run with --help for all options. See README.md for methodology and caveats.
 *
 * Exit codes: 0 ok, 2 invalid arguments / output file, 3 association timeout.
 */

#include "ns3/applications-module.h"
#include "ns3/config-store-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-apps-module.h"
#include "ns3/internet-module.h"
#include "ns3/mobility-module.h"
#include "ns3/network-module.h"
#include "ns3/spectrum-module.h"
#include "ns3/wifi-module.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("WifiPing");

namespace
{

// ---------------------------------------------------------------- configuration

struct SimConfig
{
    std::string standard = "ax";    // ac (Wi-Fi 5) or ax (Wi-Fi 6)
    uint32_t numClients = 10;
    double distance = 5.0;          // client-AP distance (m)
    uint32_t width = 80;            // channel width (MHz)
    std::string mcs = "7";          // 0..9 (ac), 0..11 (ax), or "max"
    std::string rateControl = "constant"; // constant (uses --mcs) or ideal
    uint32_t gi = 800;              // guard interval (ns): ac 400|800, ax 800|1600|3200
    std::string phy = "auto";       // auto | yans | spectrum
    bool ofdma = true;              // ax only: DL/UL OFDMA via the AP's MU scheduler
    uint32_t muStas = 4;            // ax only: max clients per OFDMA transmission
    bool ulOfdma = true;            // ax only: trigger-based UL OFDMA (with BSRP)
    std::string dlAck = "su";       // ax only: DL OFDMA ack sequence: su | mu-bar | aggr-mu-bar
    double muEdcaTimer = 0.0;       // ax only: MU EDCA timer (ms), 0 = MU EDCA off
    uint32_t muEdcaAifsn = 0;       // ax only: AIFSN while the timer runs; 0 = no EDCA access
    double duration = 30.0;         // measurement window (s)
    double warmup = 1.0;            // after all clients associate, before measuring (s)
    double drain = 1.0;             // after the window, for late replies (s)
    double assocTimeout = 60.0;     // give up if not all associated by then (s)
    double interval = 0.1;          // ping interval per client (s)
    uint32_t size = 1024;           // ICMP payload (bytes)
    double bgUpMbps = 0.0;          // UDP background load per client, client -> AP
    double bgDownMbps = 0.0;        // UDP background load per client, AP -> client
    bool staticArp = true;          // pre-fill ARP caches
    bool aggregation = true;        // A-MPDU/A-MSDU; false = one MPDU per transmission
    uint32_t run = 1;               // RNG run number
    std::string output = "results.csv";
    std::string saveConfig;         // write all ns-3 attributes to this file

    // Resolved from the above by Validate().
    uint32_t mcsValue = 0;
    std::string phyResolved;
    bool isAx = true;
};

// Returns an empty string if valid, otherwise the error message.
std::string
Validate(SimConfig& c)
{
    std::ostringstream err;
    if (c.standard == "wifi5" || c.standard == "5") c.standard = "ac";
    if (c.standard == "wifi6" || c.standard == "6") c.standard = "ax";
    if (c.standard != "ac" && c.standard != "ax")
        return "--standard must be ac (Wi-Fi 5) or ax (Wi-Fi 6)";
    c.isAx = (c.standard == "ax");

    if (c.numClients == 0) return "--numClients must be > 0";
    if (c.numClients > 1000) return "--numClients must be <= 1000";
    if (c.distance <= 0) return "--distance must be > 0";
    if (c.width != 20 && c.width != 40 && c.width != 80 && c.width != 160)
        return "--width must be 20, 40, 80 or 160";

    if (c.rateControl != "constant" && c.rateControl != "ideal")
        return "--rateControl must be constant or ideal";

    const uint32_t maxMcs = c.isAx ? 11 : 9;
    if (c.mcs == "max") {
        c.mcsValue = maxMcs;
        // VHT MCS 9 is not defined for 20 MHz with one spatial stream.
        while (!c.isAx && !VhtPhy::IsCombinationAllowed(c.mcsValue, MHz_u(c.width), 1))
            c.mcsValue--;
    } else {
        char* end = nullptr;
        long v = std::strtol(c.mcs.c_str(), &end, 10);
        if (c.mcs.empty() || *end != '\0' || v < 0 || v > static_cast<long>(maxMcs)) {
            err << "--mcs must be 0.." << maxMcs << " or max for 802.11" << c.standard;
            return err.str();
        }
        c.mcsValue = static_cast<uint32_t>(v);
        if (!c.isAx && !VhtPhy::IsCombinationAllowed(c.mcsValue, MHz_u(c.width), 1)) {
            err << "VHT MCS " << c.mcsValue << " is not allowed at " << c.width
                << " MHz with one spatial stream";
            return err.str();
        }
    }
    if (c.rateControl == "ideal") c.mcs = "ideal";
    else c.mcs = std::to_string(c.mcsValue);

    if (c.isAx) {
        if (c.gi != 800 && c.gi != 1600 && c.gi != 3200)
            return "--gi must be 800, 1600 or 3200 for 802.11ax";
    } else {
        if (c.gi != 400 && c.gi != 800) return "--gi must be 400 or 800 for 802.11ac";
    }

    if (!c.isAx) {
        // OFDMA options do not exist in 802.11ac; normalise so output rows are clean.
        c.ofdma = false;
    } else if (c.ofdma) {
        if (c.muStas == 0) return "--muStas must be > 0";
        if (c.dlAck != "su" && c.dlAck != "mu-bar" && c.dlAck != "aggr-mu-bar")
            return "--dlAck must be su, mu-bar or aggr-mu-bar";
        // The timer is signalled in units of 8 TU (8.192 ms), at most 255 units.
        if (c.muEdcaTimer < 0 || c.muEdcaTimer > 255 * 8.192)
            return "--muEdcaTimer must be 0..2088.96 ms";
        if (c.muEdcaAifsn == 1 || c.muEdcaAifsn > 15)
            return "--muEdcaAifsn must be 0 (no EDCA access while the timer runs) or 2..15";
    }

    if (c.phy == "auto") c.phyResolved = c.ofdma ? "spectrum" : "yans";
    else if (c.phy == "yans" || c.phy == "spectrum") c.phyResolved = c.phy;
    else return "--phy must be auto, yans or spectrum";
    if (c.ofdma && c.phyResolved == "yans")
        return "OFDMA needs --phy=spectrum (ns-3's YansWifiPhy cannot carry multi-user PPDUs)";

    if (c.duration <= 0) return "--duration must be > 0";
    if (c.warmup < 0 || c.drain < 0) return "--warmup and --drain must be >= 0";
    if (c.assocTimeout <= 0) return "--assocTimeout must be > 0";
    if (c.interval <= 0) return "--interval must be > 0";
    if (c.size < 16) return "--size must be >= 16";
    // Ping sequence numbers are 16 bit; keep them unique per client.
    if ((c.duration + c.drain + 2 * c.interval) / c.interval > 65000)
        return "--duration / --interval is too large (more than 65000 pings per client)";
    if (c.bgUpMbps < 0 || c.bgDownMbps < 0) return "--bgUpMbps/--bgDownMbps must be >= 0";
    if (c.output.empty()) return "--output must not be empty";
    return "";
}

// ------------------------------------------------------------------ CSV schema

const std::vector<std::string> kCsvColumns = {
    // configuration
    "standard", "numClients", "distance", "width", "mcs", "rateControl", "gi", "phy", "ofdma",
    "muStas", "ulOfdma", "dlAck", "muEdcaTimer", "muEdcaAifsn", "duration", "warmup", "drain", "interval", "size", "bgUpMbps",
    "bgDownMbps", "staticArp", "aggregation", "run",
    // results
    "assocTime", "pingsSent", "pingsReceived", "lossPct", "rttMin", "rttMean", "rttStd",
    "rttP50", "rttP95", "rttP99", "rttMax", "bgUpRxMbps", "bgDownRxMbps", "staDataTx",
    "staDataAcked", "ppduTotal",
    "ppduDlMu", "ppduUlMu", "wallSeconds"};

std::string
CsvHeader()
{
    std::string h;
    for (size_t i = 0; i < kCsvColumns.size(); ++i) h += (i ? "," : "") + kCsvColumns[i];
    return h;
}

// Creates the file with a header, or checks that an existing file has the same
// header, so rows from different program versions are never mixed.
std::string
PrepareOutput(const std::string& path)
{
    std::ifstream in(path);
    std::string first;
    if (in.good() && std::getline(in, first) && !first.empty()) {
        if (first != CsvHeader())
            return "output file " + path + " has a different header (written by another "
                   "version?); use a new --output file";
        return "";
    }
    in.close();
    std::ofstream out(path, std::ios::app);
    if (!out) return "cannot write output file " + path;
    out << CsvHeader() << "\n";
    return "";
}

// ------------------------------------------------------------------ run state

struct State
{
    SimConfig cfg;
    NodeContainer apNode;
    NodeContainer staNodes;
    Ipv4Address apAddress;
    std::vector<Ipv4Address> staAddresses;
    Ptr<UniformRandomVariable> startJitter;

    std::set<uint32_t> associated;
    bool started = false;      // all clients associated
    int exitCode = 0;
    double assocTime = -1;
    double windowStart = -1;   // measurement window [windowStart, windowEnd)
    double windowEnd = -1;

    // Pings sent inside the window, keyed by (node id, sequence number).
    std::set<uint64_t> countedPings;
    uint64_t pingsSent = 0;
    std::vector<double> rtts;  // ms, replies to counted pings only

    uint64_t ppduTotal = 0;
    uint64_t ppduDlMu = 0;
    // Data frames sent by clients (every attempt, retries included) and those
    // acknowledged: 1 - acked/tx is the collision probability per attempt.
    uint64_t staDataTx = 0;
    uint64_t staDataAcked = 0;
    uint64_t ppduUlMu = 0;

    Ptr<PacketSink> upSink;               // on the AP
    std::vector<Ptr<PacketSink>> downSinks;
    uint64_t upRxAtStart = 0;
    uint64_t downRxAtStart = 0;
    uint64_t upRxInWindow = 0;
    uint64_t downRxInWindow = 0;
};

State g;

uint32_t
NodeIdFromContext(const std::string& context)
{
    // "/NodeList/<id>/..."
    const size_t start = std::string("/NodeList/").size();
    return static_cast<uint32_t>(std::stoul(context.substr(start, context.find('/', start) - start)));
}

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
    g.countedPings.insert((static_cast<uint64_t>(NodeIdFromContext(context)) << 16) | seq);
    g.pingsSent++;
}

void
OnPingRtt(std::string context, uint16_t seq, Time rtt)
{
    const uint64_t key = (static_cast<uint64_t>(NodeIdFromContext(context)) << 16) | seq;
    if (g.countedPings.count(key)) g.rtts.push_back(rtt.GetNanoSeconds() / 1e6);
}

void
OnPhyTx(std::string context, WifiConstPsduMap psdus, WifiTxVector txVector, double)
{
    if (!InWindow()) return;
    g.ppduTotal++;
    if (NodeIdFromContext(context) != g.apNode.Get(0)->GetId()) {
        for (const auto& [staId, psdu] : psdus)
            for (std::size_t i = 0; i < psdu->GetNMpdus(); ++i)
                if (psdu->GetHeader(i).IsQosData()) g.staDataTx++;
    }
    if (txVector.IsDlMu()) g.ppduDlMu++;
    if (txVector.IsUlMu()) g.ppduUlMu++;
}

void
OnStaAcked(Ptr<const WifiMpdu> mpdu)
{
    if (InWindow() && mpdu->GetHeader().IsQosData()) g.staDataAcked++;
}

uint64_t
TotalDownRx()
{
    uint64_t total = 0;
    for (const auto& s : g.downSinks) total += s->GetTotalRx();
    return total;
}

void
OnWindowStart()
{
    if (g.upSink) g.upRxAtStart = g.upSink->GetTotalRx();
    g.downRxAtStart = TotalDownRx();
}

void
OnWindowEnd()
{
    if (g.upSink) g.upRxInWindow = g.upSink->GetTotalRx() - g.upRxAtStart;
    g.downRxInWindow = TotalDownRx() - g.downRxAtStart;
}

// ------------------------------------------------------------------ traffic

void
InstallBackgroundTraffic(double stopAt)
{
    const SimConfig& c = g.cfg;
    const double now = Simulator::Now().GetSeconds();
    const uint16_t upPort = 9;
    const uint16_t downPort = 10;
    const uint32_t pktSize = 1400;

    auto makeOnOff = [&](Address dst, double mbps) {
        OnOffHelper onoff("ns3::UdpSocketFactory", dst);
        onoff.SetConstantRate(DataRate(static_cast<uint64_t>(mbps * 1e6)), pktSize);
        return onoff;
    };

    if (c.bgUpMbps > 0) {
        PacketSinkHelper sink("ns3::UdpSocketFactory",
                              InetSocketAddress(Ipv4Address::GetAny(), upPort));
        ApplicationContainer s = sink.Install(g.apNode.Get(0));
        s.Start(Seconds(0));
        g.upSink = DynamicCast<PacketSink>(s.Get(0));
        for (uint32_t i = 0; i < c.numClients; ++i) {
            ApplicationContainer a = makeOnOff(InetSocketAddress(g.apAddress, upPort), c.bgUpMbps)
                                         .Install(g.staNodes.Get(i));
            a.Start(Seconds(g.startJitter->GetValue(0.0, 0.01)));
            a.Stop(Seconds(stopAt - now));
        }
    }
    if (c.bgDownMbps > 0) {
        for (uint32_t i = 0; i < c.numClients; ++i) {
            PacketSinkHelper sink("ns3::UdpSocketFactory",
                                  InetSocketAddress(Ipv4Address::GetAny(), downPort));
            ApplicationContainer s = sink.Install(g.staNodes.Get(i));
            s.Start(Seconds(0));
            g.downSinks.push_back(DynamicCast<PacketSink>(s.Get(0)));
            ApplicationContainer a =
                makeOnOff(InetSocketAddress(g.staAddresses[i], downPort), c.bgDownMbps)
                    .Install(g.apNode.Get(0));
            a.Start(Seconds(g.startJitter->GetValue(0.0, 0.01)));
            a.Stop(Seconds(stopAt - now));
        }
    }
}

void
InstallPings(double stopAt)
{
    const SimConfig& c = g.cfg;
    const double now = Simulator::Now().GetSeconds();
    for (uint32_t i = 0; i < c.numClients; ++i) {
        PingHelper ping(g.apAddress);
        ping.SetAttribute("Interval", TimeValue(Seconds(c.interval)));
        ping.SetAttribute("Size", UintegerValue(c.size));
        ping.SetAttribute("VerboseMode", EnumValue(Ping::VerboseMode::SILENT));
        ApplicationContainer app = ping.Install(g.staNodes.Get(i));
        // Random offset within one interval so clients are not synchronised.
        app.Start(Seconds(g.startJitter->GetValue(0.0, c.interval)));
        app.Stop(Seconds(stopAt - now));
    }
    Config::Connect("/NodeList/*/ApplicationList/*/$ns3::Ping/Tx", MakeCallback(&OnPingTx));
    Config::Connect("/NodeList/*/ApplicationList/*/$ns3::Ping/Rtt", MakeCallback(&OnPingRtt));
}

// Called once every client is associated. Timeline from here:
//   traffic starts -> warmup (queues reach steady state) -> measurement window
//   -> drain (replies to the last counted pings) -> stop.
// Pings keep running through the drain so the load does not drop at the end.
void
OnAllAssociated()
{
    const SimConfig& c = g.cfg;
    const double now = Simulator::Now().GetSeconds();
    g.assocTime = now;
    g.windowStart = now + c.warmup + c.interval; // every client has sent its first ping
    g.windowEnd = g.windowStart + c.duration;
    const double stopAt = g.windowEnd + c.drain;

    std::cout << "All " << c.numClients << " clients associated at t=" << std::fixed
              << std::setprecision(3) << now << " s; measuring " << g.windowStart << "-"
              << g.windowEnd << " s\n";

    InstallBackgroundTraffic(stopAt);
    InstallPings(stopAt);
    Simulator::Schedule(Seconds(g.windowStart - now), &OnWindowStart);
    Simulator::Schedule(Seconds(g.windowEnd - now), &OnWindowEnd);
    Simulator::Stop(Seconds(stopAt - now));
}

void
OnAssoc(std::string context, Mac48Address)
{
    g.associated.insert(NodeIdFromContext(context));
    if (!g.started && g.associated.size() >= g.cfg.numClients) {
        g.started = true;
        Simulator::ScheduleNow(&OnAllAssociated);
    }
}

void
OnAssocTimeout()
{
    if (g.started) return;
    std::cerr << "error: only " << g.associated.size() << " of " << g.cfg.numClients
              << " clients associated within " << g.cfg.assocTimeout
              << " s (raise --assocTimeout)\n";
    g.exitCode = 3;
    Simulator::Stop();
}

// ------------------------------------------------------------------ statistics

double
Percentile(const std::vector<double>& sorted, double p)
{
    // Linear interpolation between closest ranks (same as numpy's default).
    if (sorted.empty()) return std::numeric_limits<double>::quiet_NaN();
    const double pos = p / 100.0 * (sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(pos));
    const size_t hi = std::min(lo + 1, sorted.size() - 1);
    return sorted[lo] + (pos - lo) * (sorted[hi] - sorted[lo]);
}

std::string
Num(double v, int precision = 4)
{
    if (std::isnan(v)) return "";
    std::ostringstream o;
    o << std::fixed << std::setprecision(precision) << v;
    return o.str();
}

void
Report(double wallSeconds)
{
    const SimConfig& c = g.cfg;
    std::vector<double> s = g.rtts;
    std::sort(s.begin(), s.end());
    const uint64_t received = s.size();
    const double loss =
        g.pingsSent ? 100.0 * static_cast<double>(g.pingsSent - received) / g.pingsSent : NAN;

    double mean = NAN;
    double stdev = NAN;
    if (!s.empty()) {
        double sum = 0;
        for (double v : s) sum += v;
        mean = sum / s.size();
        double sq = 0;
        for (double v : s) sq += (v - mean) * (v - mean);
        stdev = s.size() > 1 ? std::sqrt(sq / (s.size() - 1)) : 0.0; // sample std dev
    }
    const double rttMin = s.empty() ? NAN : s.front();
    const double rttMax = s.empty() ? NAN : s.back();
    const double p50 = Percentile(s, 50);
    const double p95 = Percentile(s, 95);
    const double p99 = Percentile(s, 99);
    const double upMbps = c.bgUpMbps > 0 ? g.upRxInWindow * 8.0 / c.duration / 1e6 : NAN;
    const double downMbps = c.bgDownMbps > 0 ? g.downRxInWindow * 8.0 / c.duration / 1e6 : NAN;

    std::cout << std::fixed << std::setprecision(3) << "\nPings: " << g.pingsSent
              << " sent, " << received << " received, loss " << Num(loss, 3) << " %\n"
              << "RTT ms: min " << Num(rttMin, 3) << "  p50 " << Num(p50, 3) << "  mean "
              << Num(mean, 3) << "  p95 " << Num(p95, 3) << "  p99 " << Num(p99, 3) << "  max "
              << Num(rttMax, 3) << "  std " << Num(stdev, 3) << "\n";
    if (c.bgUpMbps > 0 || c.bgDownMbps > 0)
        std::cout << "Background received (total Mbit/s): up " << Num(upMbps, 2) << " of "
                  << Num(c.bgUpMbps * c.numClients, 2) << ", down " << Num(downMbps, 2)
                  << " of " << Num(c.bgDownMbps * c.numClients, 2) << "\n";
    std::cout << "PPDUs in window: " << g.ppduTotal << " (DL OFDMA " << g.ppduDlMu
              << ", UL OFDMA " << g.ppduUlMu << ")\n";

    std::ostringstream row;
    row << c.standard << "," << c.numClients << "," << Num(c.distance, 2) << "," << c.width << ","
        << c.mcs << "," << c.rateControl << "," << c.gi << "," << c.phyResolved << ","
        << (c.ofdma ? "true" : "false") << "," << (c.ofdma ? std::to_string(c.muStas) : "") << ","
        << (c.ofdma ? (c.ulOfdma ? "true" : "false") : "") << "," << (c.ofdma ? c.dlAck : "")
        << "," << (c.ofdma ? Num(c.muEdcaTimer, 3) : "") << ","
        << (c.ofdma && c.muEdcaTimer > 0 ? std::to_string(c.muEdcaAifsn) : "") << "," << Num(c.duration, 3) << "," << Num(c.warmup, 3) << "," << Num(c.drain, 3) << ","
        << Num(c.interval, 4) << "," << c.size << "," << Num(c.bgUpMbps, 3) << ","
        << Num(c.bgDownMbps, 3) << "," << (c.staticArp ? "true" : "false") << ","
        << (c.aggregation ? "true" : "false") << "," << c.run << ","
        << Num(g.assocTime, 4) << "," << g.pingsSent << "," << received << "," << Num(loss)
        << "," << Num(rttMin) << "," << Num(mean) << "," << Num(stdev) << "," << Num(p50) << ","
        << Num(p95) << "," << Num(p99) << "," << Num(rttMax) << "," << Num(upMbps) << ","
        << Num(downMbps) << "," << g.staDataTx << "," << g.staDataAcked << ","
        << g.ppduTotal << "," << g.ppduDlMu << "," << g.ppduUlMu << ","
        << Num(wallSeconds, 1);

    std::ofstream out(c.output, std::ios::app);
    out << row.str() << "\n";
    std::cout << "Row appended to " << c.output << "\n";
}

} // namespace

// ------------------------------------------------------------------ main

int
main(int argc, char* argv[])
{
    const auto wallStart = std::chrono::steady_clock::now();
    SimConfig& c = g.cfg;

    CommandLine cmd(__FILE__);
    cmd.Usage("Ping latency of Wi-Fi 5 (802.11ac) vs Wi-Fi 6 (802.11ax): one AP, N clients.");
    cmd.AddValue("standard", "ac (Wi-Fi 5) or ax (Wi-Fi 6)", c.standard);
    cmd.AddValue("numClients", "Number of clients", c.numClients);
    cmd.AddValue("distance", "Client-AP distance in metres", c.distance);
    cmd.AddValue("width", "Channel width in MHz: 20, 40, 80, 160", c.width);
    cmd.AddValue("mcs", "MCS: 0-9 (ac), 0-11 (ax) or max; used with --rateControl=constant",
                 c.mcs);
    cmd.AddValue("rateControl", "constant (fixed --mcs) or ideal (SNR-based)", c.rateControl);
    cmd.AddValue("gi", "Guard interval in ns: ac 400|800, ax 800|1600|3200", c.gi);
    cmd.AddValue("phy", "PHY model: auto (spectrum if OFDMA, else yans), yans, spectrum", c.phy);
    cmd.AddValue("ofdma", "ax only: enable OFDMA (AP multi-user scheduler)", c.ofdma);
    cmd.AddValue("muStas", "ax only: max clients per OFDMA transmission", c.muStas);
    cmd.AddValue("ulOfdma", "ax only: enable trigger-based UL OFDMA", c.ulOfdma);
    cmd.AddValue("dlAck", "ax only: DL OFDMA ack sequence: su, mu-bar, aggr-mu-bar", c.dlAck);
    cmd.AddValue("muEdcaTimer", "ax only: MU EDCA timer in ms (0 = off); rounded up to 8.192 ms",
                 c.muEdcaTimer);
    cmd.AddValue("muEdcaAifsn", "ax only: AIFSN while the MU EDCA timer runs (0 = no EDCA)",
                 c.muEdcaAifsn);
    cmd.AddValue("duration", "Measurement window in seconds", c.duration);
    cmd.AddValue("warmup", "Seconds between traffic start and measurement start", c.warmup);
    cmd.AddValue("drain", "Seconds after the window to wait for late replies", c.drain);
    cmd.AddValue("assocTimeout", "Fail if clients are not associated by then (s)",
                 c.assocTimeout);
    cmd.AddValue("interval", "Ping interval per client in seconds", c.interval);
    cmd.AddValue("size", "Ping payload in bytes", c.size);
    cmd.AddValue("bgUpMbps", "UDP background load per client, client to AP (Mbit/s)",
                 c.bgUpMbps);
    cmd.AddValue("bgDownMbps", "UDP background load per client, AP to client (Mbit/s)",
                 c.bgDownMbps);
    cmd.AddValue("staticArp", "Pre-fill ARP caches (no ARP delay on first pings)", c.staticArp);
    cmd.AddValue("aggregation",
                 "Frame aggregation (A-MPDU, A-MSDU); false = one frame per transmission, "
                 "as in Bianchi's DCF model",
                 c.aggregation);
    cmd.AddValue("run", "RNG run number (independent replication)", c.run);
    cmd.AddValue("output", "CSV file to append the result row to", c.output);
    cmd.AddValue("saveConfig", "Write every ns-3 attribute of this run to this file",
                 c.saveConfig);
    cmd.Parse(argc, argv);

    if (std::string e = Validate(c); !e.empty()) {
        std::cerr << "error: " << e << "\n";
        return 2;
    }
    if (std::string e = PrepareOutput(c.output); !e.empty()) {
        std::cerr << "error: " << e << "\n";
        return 2;
    }

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(c.run);

    std::cout << "802.11" << c.standard << (c.isAx ? " (Wi-Fi 6)" : " (Wi-Fi 5)") << ", "
              << c.numClients << " clients at " << c.distance << " m, " << c.width
              << " MHz, MCS " << c.mcs << ", GI " << c.gi << " ns, PHY " << c.phyResolved
              << (c.isAx ? (c.ofdma ? ", OFDMA on" : ", OFDMA off") : "") << ", run " << c.run
              << "\n";

    g.apNode.Create(1);
    g.staNodes.Create(c.numClients);

    // --- PHY. Both models use the propagation of YansWifiChannelHelper::Default()
    // (log-distance loss, speed-of-light delay); without OFDMA they give identical
    // results, so ac (yans) and ax (spectrum) runs stay comparable.
    const StringValue channelSettings("{0, " + std::to_string(c.width) + ", BAND_5GHZ, 0}");
    YansWifiPhyHelper yansPhy;
    SpectrumWifiPhyHelper spectrumPhy;
    if (c.phyResolved == "spectrum") {
        auto channel = CreateObject<MultiModelSpectrumChannel>();
        channel->AddPropagationLossModel(CreateObject<LogDistancePropagationLossModel>());
        channel->SetPropagationDelayModel(CreateObject<ConstantSpeedPropagationDelayModel>());
        spectrumPhy.SetChannel(channel);
        spectrumPhy.Set("ChannelSettings", channelSettings);
    } else {
        yansPhy.SetChannel(YansWifiChannelHelper::Default().Create());
        yansPhy.Set("ChannelSettings", channelSettings);
    }
    WifiPhyHelper& phy = (c.phyResolved == "spectrum")
                             ? static_cast<WifiPhyHelper&>(spectrumPhy)
                             : static_cast<WifiPhyHelper&>(yansPhy);

    // --- Standard, rate and guard interval.
    WifiHelper wifi;
    wifi.SetStandard(c.isAx ? WIFI_STANDARD_80211ax : WIFI_STANDARD_80211ac);
    if (c.rateControl == "ideal") {
        wifi.SetRemoteStationManager("ns3::IdealWifiManager");
    } else {
        const std::string dataMode = (c.isAx ? "HeMcs" : "VhtMcs") + std::to_string(c.mcsValue);
        // Control frames (ACK, BlockAck, triggers' responses) use the legacy OFDM rate
        // matching the data MCS, as real devices do and as the ns-3 examples configure.
        const uint64_t refRate = c.isAx ? HePhy::GetNonHtReferenceRate(c.mcsValue)
                                        : VhtPhy::GetNonHtReferenceRate(c.mcsValue);
        const std::string ctrlMode = "OfdmRate" + std::to_string(refRate / 1000000) + "Mbps";
        wifi.SetRemoteStationManager("ns3::ConstantRateWifiManager",
                                     "DataMode", StringValue(dataMode),
                                     "ControlMode", StringValue(ctrlMode));
    }
    if (c.isAx) {
        // ns-3's default HE guard interval is 3200 ns; always set it explicitly.
        wifi.ConfigHeOptions("GuardInterval", TimeValue(NanoSeconds(c.gi)));
        if (c.ofdma && c.muEdcaTimer > 0) {
            // MU EDCA: after taking part in a trigger-based UL transmission, clients use
            // these (less aggressive) EDCA parameters until the timer expires, so the AP
            // wins the channel more easily to schedule OFDMA. CW values as in ns-3's
            // OFDMA tests. The timer is carried in units of 8 TU = 8.192 ms.
            // ns-3 requires the parameters for all four access categories; all traffic
            // here is best effort, so the same values are used for each.
            const uint32_t units = static_cast<uint32_t>(std::ceil(c.muEdcaTimer / 8.192));
            const TimeValue timer(MicroSeconds(8192 * units));
            for (const std::string ac : {"Be", "Bk", "Vi", "Vo"}) {
                wifi.ConfigHeOptions("Mu" + ac + "Aifsn", UintegerValue(c.muEdcaAifsn),
                                     "Mu" + ac + "CwMin", UintegerValue(127),
                                     "Mu" + ac + "CwMax", UintegerValue(2047),
                                     ac + "MuEdcaTimer", timer);
            }
        }
    } else {
        wifi.ConfigHtOptions("ShortGuardIntervalSupported", BooleanValue(c.gi == 400));
    }

    if (c.ofdma) {
        const char* ackTypes[] = {"su", "mu-bar", "aggr-mu-bar"};
        const WifiAcknowledgment::Method ackMethods[] = {
            WifiAcknowledgment::DL_MU_BAR_BA_SEQUENCE,
            WifiAcknowledgment::DL_MU_TF_MU_BAR,
            WifiAcknowledgment::DL_MU_AGGREGATE_TF};
        for (int i = 0; i < 3; ++i)
            if (c.dlAck == ackTypes[i])
                Config::SetDefault("ns3::WifiDefaultAckManager::DlMuAckSequenceType",
                                   EnumValue(ackMethods[i]));
    }

    // --- MAC.
    WifiMacHelper mac;
    if (!c.aggregation) {
        for (const std::string ac : {"BE", "BK", "VI", "VO"}) {
            Config::SetDefault("ns3::WifiMac::" + ac + "_MaxAmpduSize", UintegerValue(0));
            Config::SetDefault("ns3::WifiMac::" + ac + "_MaxAmsduSize", UintegerValue(0));
        }
    }
    const Ssid ssid("wifi-ping");
    mac.SetType("ns3::StaWifiMac",
                "Ssid", SsidValue(ssid),
                "ActiveProbing", BooleanValue(false),
                // Never disassociate on missed beacons. When many clients associate at
                // once, ns-3's beacon watchdog fires right after association and the
                // client is disassociated; after re-associating, the AP silently drops
                // its traffic. Nodes are static here, so this detection is not needed.
                "MaxMissedBeacons", UintegerValue(std::numeric_limits<uint32_t>::max()));
    NetDeviceContainer staDevices = wifi.Install(phy, mac, g.staNodes);

    if (c.ofdma) {
        mac.SetMultiUserScheduler("ns3::RrMultiUserScheduler",
                                  "EnableUlOfdma", BooleanValue(c.ulOfdma),
                                  "EnableBsrp", BooleanValue(c.ulOfdma),
                                  "NStations", UintegerValue(c.muStas));
    }
    mac.SetType("ns3::ApWifiMac", "Ssid", SsidValue(ssid));
    NetDeviceContainer apDevice = wifi.Install(phy, mac, g.apNode);

    int64_t stream = 100;
    stream += wifi.AssignStreams(staDevices, stream);
    stream += wifi.AssignStreams(apDevice, stream);

    // --- Positions: AP at the origin, clients evenly spaced on a circle.
    MobilityHelper mobility;
    auto positions = CreateObject<ListPositionAllocator>();
    positions->Add(Vector(0.0, 0.0, 0.0));
    for (uint32_t i = 0; i < c.numClients; ++i) {
        const double angle = 2.0 * M_PI * i / c.numClients;
        positions->Add(Vector(c.distance * std::cos(angle), c.distance * std::sin(angle), 0.0));
    }
    mobility.SetPositionAllocator(positions);
    mobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mobility.Install(g.apNode);
    mobility.Install(g.staNodes);

    // --- IP.
    InternetStackHelper stack;
    stack.Install(g.apNode);
    stack.Install(g.staNodes);
    Ipv4AddressHelper address;
    address.SetBase("10.0.0.0", "255.255.252.0"); // room for 1000 clients
    g.apAddress = address.Assign(apDevice).GetAddress(0);
    Ipv4InterfaceContainer staIfs = address.Assign(staDevices);
    for (uint32_t i = 0; i < staIfs.GetN(); ++i) g.staAddresses.push_back(staIfs.GetAddress(i));

    // Without this every client's first ping waits for ARP; with many clients the
    // broadcast ARP requests collide and ns-3 waits its 1 s ARP timeout.
    if (c.staticArp) {
        NeighborCacheHelper neighborCache;
        neighborCache.PopulateNeighborCache();
    }

    g.startJitter = CreateObject<UniformRandomVariable>();
    g.startJitter->SetStream(stream++);

    Config::Connect("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Mac/$ns3::StaWifiMac/Assoc",
                    MakeCallback(&OnAssoc));
    Config::Connect("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Phy/PhyTxPsduBegin",
                    MakeCallback(&OnPhyTx));
    Config::ConnectWithoutContext(
        "/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Mac/$ns3::StaWifiMac/AckedMpdu",
        MakeCallback(&OnStaAcked));
    Simulator::Schedule(Seconds(c.assocTimeout), &OnAssocTimeout);

    if (!c.saveConfig.empty()) {
        // Every attribute default and the attributes of every object, as plain text.
        Config::SetDefault("ns3::ConfigStore::Filename", StringValue(c.saveConfig));
        Config::SetDefault("ns3::ConfigStore::FileFormat", StringValue("RawText"));
        Config::SetDefault("ns3::ConfigStore::Mode", StringValue("Save"));
        ConfigStore store;
        store.ConfigureDefaults();
        store.ConfigureAttributes();
    }

    Simulator::Run();
    Simulator::Destroy();

    if (g.exitCode != 0) return g.exitCode;
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart).count();
    Report(wall);
    return 0;
}
