#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/wifi-module.h"
#include "ns3/mobility-module.h"
#include "ns3/internet-apps-module.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("WiFi5Ping");

std::vector<double> allRtts;   // RTT samples in milliseconds (fractional)
uint32_t totalPings = 0;       // echo requests actually transmitted
uint32_t successfulPings = 0;  // echo replies received

// Scenario parameters needed by the delayed ping start.
struct PingConfig
{
    uint32_t numClients;
    double simTime;
    double pingInterval;
    double warmup;
    double drain;
    uint32_t pingSize;
    Ipv4Address apAddress;
    NodeContainer staNodes;
    Ptr<UniformRandomVariable> startJitter;
};
PingConfig g_cfg;
std::set<std::string> associatedStas;
bool pingsStarted = false;
uint32_t pingsPerClient = 0;

void PingTx(std::string context, uint16_t seqNum, Ptr<Packet> p)
{
    totalPings++;
}

void PingRtt(std::string context, uint16_t seqNum, Time rtt)
{
    // Keep sub-millisecond resolution: GetMilliSeconds() returns an integer.
    allRtts.push_back(rtt.GetNanoSeconds() / 1e6);
    successfulPings++;
}

void StartPings()
{
    double now = Simulator::Now().GetSeconds();
    double available = g_cfg.simTime - now - g_cfg.drain;
    int64_t count = static_cast<int64_t>(std::floor(available / g_cfg.pingInterval + 1e-9)) - 1;
    NS_ABORT_MSG_IF(count < 1,
                    "simTime too short: pings could only start at t=" << now << " s");
    pingsPerClient = static_cast<uint32_t>(count);

    std::cout << "Pinging from t=" << now << " s, " << pingsPerClient
              << " pings per client\n";

    for (uint32_t i = 0; i < g_cfg.numClients; ++i)
    {
        PingHelper ping(g_cfg.apAddress);
        ping.SetAttribute("Interval", TimeValue(Seconds(g_cfg.pingInterval)));
        ping.SetAttribute("Size",     UintegerValue(g_cfg.pingSize));
        ping.SetAttribute("Count",    UintegerValue(pingsPerClient));
        ping.SetAttribute("VerboseMode", EnumValue(Ping::VerboseMode::SILENT));

        // Installed while the simulation runs, so Start/Stop are relative to now.
        // Random offset within one interval so clients are not artificially
        // synchronised (which would cause collisions every interval).
        ApplicationContainer pingApp = ping.Install(g_cfg.staNodes.Get(i));
        pingApp.Start(Seconds(g_cfg.startJitter->GetValue(0.0, g_cfg.pingInterval)));
        // With Count set the app stops itself after the last reply; safety net only.
        pingApp.Stop(Seconds(g_cfg.simTime - now));
    }

    Config::Connect("/NodeList/*/ApplicationList/*/$ns3::Ping/Tx",
                    MakeCallback(&PingTx));
    Config::Connect("/NodeList/*/ApplicationList/*/$ns3::Ping/Rtt",
                    MakeCallback(&PingRtt));
}

// Pings start only once every client is associated, so association time
// (which grows with the number of clients) is never counted as packet loss.
void StaAssociated(std::string context, Mac48Address bssid)
{
    // context = /NodeList/<id>/DeviceList/...
    associatedStas.insert(context.substr(0, context.find("/DeviceList")));
    if (!pingsStarted && associatedStas.size() >= g_cfg.numClients)
    {
        pingsStarted = true;
        std::cout << "All " << g_cfg.numClients << " clients associated at t="
                  << Simulator::Now().GetSeconds() << " s\n";
        Simulator::Schedule(Seconds(g_cfg.warmup), &StartPings);
    }
}

void PrintStatistics(uint32_t numClients, uint32_t run, std::string outputFile)
{
    std::cout << "\n========================================\n";
    std::cout << "Wi-Fi 5 (802.11ac) Results\n";
    std::cout << "Clients: " << numClients << "  Run: " << run << "\n";
    std::cout << "========================================\n";

    double packetLoss = 0.0;
    if (totalPings > 0 && totalPings >= successfulPings) {
        packetLoss = ((totalPings - successfulPings) * 100.0) / totalPings;
    }

    if (!pingsStarted) {
        std::cout << "Only " << associatedStas.size() << " of " << numClients
                  << " clients associated; no pings were sent. Increase simTime.\n";
    }
    std::cout << "Pings Sent: " << totalPings << "\n";
    std::cout << "Pings Received: " << successfulPings << "\n";
    std::cout << "Packet Loss: " << std::fixed << std::setprecision(2)
              << packetLoss << "%\n";

    if (allRtts.empty()) {
        std::cout << "No RTT samples collected.\n";
        std::cout << "========================================\n\n";
        return;
    }

    double minRtt = *std::min_element(allRtts.begin(), allRtts.end());
    double maxRtt = *std::max_element(allRtts.begin(), allRtts.end());

    double sum = 0.0;
    for (double rtt : allRtts) sum += rtt;
    double avgRtt = sum / allRtts.size();

    double variance = 0.0;
    for (double rtt : allRtts)
        variance += (rtt - avgRtt) * (rtt - avgRtt);
    double stdDev = std::sqrt(variance / allRtts.size());
    double cv = (stdDev / avgRtt) * 100.0;

    std::cout << "\nLatency (RTT) in milliseconds:\n";
    std::cout << "  Min: " << std::setprecision(3) << minRtt << " ms\n";
    std::cout << "  Max: " << maxRtt << " ms\n";
    std::cout << "  Avg: " << avgRtt << " ms\n";
    std::cout << "  StdDev: " << stdDev << " ms\n";
    std::cout << "  CV: " << std::setprecision(2) << cv << "%\n";

    std::ofstream csv(outputFile, std::ios::app);
    if (csv.is_open()) {
        csv << std::fixed << std::setprecision(4)
            << numClients << ","
            << run << ","
            << minRtt << ","
            << maxRtt << ","
            << avgRtt << ","
            << stdDev << ","
            << cv << ","
            << packetLoss << "\n";
        std::cout << "\nResults saved to: " << outputFile << "\n";
    }

    std::cout << "========================================\n\n";
}

int main(int argc, char *argv[])
{
    uint32_t numClients = 10;
    double simTime = 60.0;       // total simulated time (s)
    double pingInterval = 0.1;   // time between pings per client (s)
    double warmup = 0.5;         // wait after the last client associates (s)
    double drain = 1.0;          // time after the last ping for replies to arrive (s)
    uint32_t pingSize = 1024;    // ICMP payload bytes
    bool staticArp = true;       // pre-fill ARP caches (see below)
    uint32_t run = 1;            // RNG run number (use 1..N for independent replications)
    std::string outputFile = "wifi5_results.csv";

    CommandLine cmd;
    cmd.AddValue("numClients", "Number of wireless clients", numClients);
    cmd.AddValue("simTime", "Simulation time in seconds", simTime);
    cmd.AddValue("interval", "Ping interval in seconds", pingInterval);
    cmd.AddValue("warmup", "Wait after all clients associate before pinging (s)", warmup);
    cmd.AddValue("size", "Ping payload size in bytes", pingSize);
    cmd.AddValue("staticArp", "Pre-fill ARP caches so first pings are not delayed by ARP",
                 staticArp);
    cmd.AddValue("run", "RNG run number", run);
    cmd.AddValue("output", "Output CSV file", outputFile);
    cmd.Parse(argc, argv);

    NS_ABORT_MSG_IF(numClients == 0, "numClients must be > 0");

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(run);

    std::cout << "\n========================================\n";
    std::cout << "Wi-Fi 5 (802.11ac) Ping Test\n";
    std::cout << "Clients: " << numClients << "\n";
    std::cout << "Duration: " << simTime << " seconds\n";
    std::cout << "Ping Interval: " << pingInterval << " s\n";
    std::cout << "Run: " << run << "\n";
    std::cout << "========================================\n\n";

    {
        std::ifstream testFile(outputFile);
        if (!testFile.good()) {
            std::ofstream csv(outputFile);
            csv << "NumClients,Run,MinLatency(ms),MaxLatency(ms),AvgLatency(ms),"
                << "StdDev(ms),CV(%),PacketLoss(%)\n";
        }
    }

    allRtts.clear();
    totalPings = 0;
    successfulPings = 0;

    NodeContainer apNode;
    apNode.Create(1);

    NodeContainer staNodes;
    staNodes.Create(numClients);

    YansWifiChannelHelper channel = YansWifiChannelHelper::Default();
    YansWifiPhyHelper phy;
    phy.SetChannel(channel.Create());
    // 80 MHz channel in the 5 GHz band (channel number 0 = pick default for width)
    phy.Set("ChannelSettings", StringValue("{0, 80, BAND_5GHZ, 0}"));

    WifiHelper wifi;
    wifi.SetStandard(WIFI_STANDARD_80211ac);
    wifi.SetRemoteStationManager("ns3::ConstantRateWifiManager",
                                 "DataMode",    StringValue("VhtMcs7"),
                                 "ControlMode", StringValue("VhtMcs0"));

    WifiMacHelper mac;
    Ssid ssid = Ssid("WiFi5-Test");

    mac.SetType("ns3::StaWifiMac",
                "Ssid", SsidValue(ssid),
                "ActiveProbing", BooleanValue(false),
                // Never drop the association because of missed beacons. With many
                // clients starting at once, association takes long enough that ns-3's
                // beacon watchdog fires right after it, disassociating the client;
                // after re-association the AP silently discards its traffic.
                // AP and clients are static here, so beacon loss detection is not needed.
                "MaxMissedBeacons", UintegerValue(std::numeric_limits<uint32_t>::max()));
    NetDeviceContainer staDevices = wifi.Install(phy, mac, staNodes);

    mac.SetType("ns3::ApWifiMac",
                "Ssid", SsidValue(ssid));
    NetDeviceContainer apDevice = wifi.Install(phy, mac, apNode);

    // Make the Wi-Fi random streams depend on the run number reproducibly.
    int64_t streamIndex = 100;
    streamIndex += wifi.AssignStreams(staDevices, streamIndex);
    streamIndex += wifi.AssignStreams(apDevice, streamIndex);

    MobilityHelper mobility;
    Ptr<ListPositionAllocator> positionAlloc = CreateObject<ListPositionAllocator>();
    positionAlloc->Add(Vector(0.0, 0.0, 0.0));
    for (uint32_t i = 0; i < numClients; ++i) {
        double angle = (2.0 * M_PI * i) / numClients;
        positionAlloc->Add(Vector(5.0 * std::cos(angle), 5.0 * std::sin(angle), 0.0));
    }
    mobility.SetPositionAllocator(positionAlloc);
    mobility.SetMobilityModel("ns3::ConstantPositionMobilityModel");
    mobility.Install(apNode);
    mobility.Install(staNodes);

    InternetStackHelper stack;
    stack.Install(apNode);
    stack.Install(staNodes);

    Ipv4AddressHelper address;
    address.SetBase("192.168.1.0", "255.255.255.0");
    Ipv4InterfaceContainer apInterface  = address.Assign(apDevice);
    address.Assign(staDevices);

    // Without this, every client's first ping waits for ARP. With many clients the
    // broadcast ARP requests (never retried at the MAC) collide, and ns-3 then waits
    // its 1 s ARP timeout, producing ~1000 ms outliers that dominate Max/StdDev.
    if (staticArp) {
        NeighborCacheHelper neighborCache;
        neighborCache.PopulateNeighborCache();
    }

    Ptr<UniformRandomVariable> startJitter = CreateObject<UniformRandomVariable>();
    startJitter->SetStream(streamIndex++);

    g_cfg = {numClients, simTime, pingInterval, warmup, drain, pingSize,
             apInterface.GetAddress(0), staNodes, startJitter};
    Config::Connect("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Mac/$ns3::StaWifiMac/Assoc",
                    MakeCallback(&StaAssociated));

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    PrintStatistics(numClients, run, outputFile);

    Simulator::Destroy();

    return 0;
}
