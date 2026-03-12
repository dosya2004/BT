#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/wifi-module.h"
#include "ns3/mobility-module.h"
#include "ns3/internet-apps-module.h"
#include <fstream>
#include <vector>
#include <cmath>
#include <iomanip>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("WiFi5Ping");

std::vector<double> allRtts;
uint32_t totalPings = 0;
uint32_t successfulPings = 0;

void PingRtt(std::string context, uint16_t seqNum, Time rtt)
{
    allRtts.push_back(rtt.GetMilliSeconds());
    successfulPings++;
}

void PrintStatistics(uint32_t numClients, std::string outputFile)
{
    std::cout << "\n========================================\n";
    std::cout << "Wi-Fi 5 (802.11ac) Results\n";
    std::cout << "Clients: " << numClients << "\n";
    std::cout << "========================================\n";

    double packetLoss = 0.0;
    if (totalPings > 0) {
        packetLoss = ((totalPings - successfulPings) * 100.0) / totalPings;
    }

    std::cout << "Pings Sent: " << totalPings << "\n";
    std::cout << "Pings Received: " << successfulPings << "\n";
    std::cout << "Packet Loss: " << std::fixed << std::setprecision(2)
              << packetLoss << "%\n";

    if (!allRtts.empty())
    {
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
        std::cout << "  Min: " << std::fixed << std::setprecision(3) << minRtt << " ms\n";
        std::cout << "  Max: " << maxRtt << " ms\n";
        std::cout << "  Avg: " << avgRtt << " ms\n";
        std::cout << "  StdDev: " << stdDev << " ms\n";
        std::cout << "  CV: " << std::setprecision(2) << cv << "%\n";

        std::ofstream csv;
        csv.open(outputFile, std::ios::app);
        if (csv.is_open()) {
            csv << numClients << ","
                << minRtt << ","
                << maxRtt << ","
                << avgRtt << ","
                << stdDev << ","
                << cv << ","
                << packetLoss << "\n";
            csv.close();
            std::cout << "\nResults saved to: " << outputFile << "\n";
        }
    }

    std::cout << "========================================\n\n";
}

int main(int argc, char *argv[])
{
    uint32_t numClients = 10;
    double simTime = 60.0;
    double pingInterval = 0.1;
    std::string outputFile = "wifi5_results.csv";

    CommandLine cmd;
    cmd.AddValue("numClients", "Number of wireless clients", numClients);
    cmd.AddValue("simTime", "Simulation time in seconds", simTime);
    cmd.AddValue("output", "Output CSV file", outputFile);
    cmd.Parse(argc, argv);

    RngSeedManager::SetSeed(1);
    RngSeedManager::SetRun(1);

    std::cout << "\n========================================\n";
    std::cout << "Wi-Fi 5 (802.11ac) Ping Test\n";
    std::cout << "Clients: " << numClients << "\n";
    std::cout << "Duration: " << simTime << " seconds\n";
    std::cout << "Ping Interval: " << pingInterval << " s\n";
    std::cout << "========================================\n\n";

    std::ifstream testFile(outputFile);
    if (!testFile.good()) {
        std::ofstream csv(outputFile);
        csv << "NumClients,MinLatency(ms),MaxLatency(ms),AvgLatency(ms),"
            << "StdDev(ms),CV(%),PacketLoss(%)\n";
        csv.close();
    }
    testFile.close();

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

    WifiHelper wifi;
    wifi.SetStandard(WIFI_STANDARD_80211ac);
    wifi.SetRemoteStationManager("ns3::ConstantRateWifiManager",
                                 "DataMode",    StringValue("VhtMcs7"),
                                 "ControlMode", StringValue("VhtMcs0"));

    WifiMacHelper mac;
    Ssid ssid = Ssid("WiFi5-Test");

    mac.SetType("ns3::StaWifiMac",
                "Ssid", SsidValue(ssid),
                "ActiveProbing", BooleanValue(false));
    NetDeviceContainer staDevices = wifi.Install(phy, mac, staNodes);

    mac.SetType("ns3::ApWifiMac",
                "Ssid", SsidValue(ssid));
    NetDeviceContainer apDevice = wifi.Install(phy, mac, apNode);

    Config::Set("/NodeList/*/DeviceList/*/$ns3::WifiNetDevice/Phy/ChannelSettings",
                StringValue("{0, 80, BAND_5GHZ, 0}"));

    MobilityHelper mobility;
    Ptr<ListPositionAllocator> positionAlloc = CreateObject<ListPositionAllocator>();
    positionAlloc->Add(Vector(0.0, 0.0, 0.0));
    for (uint32_t i = 0; i < numClients; ++i) {
        double angle = (2.0 * M_PI * i) / numClients;
        positionAlloc->Add(Vector(5.0 * cos(angle), 5.0 * sin(angle), 0.0));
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
    Ipv4InterfaceContainer staInterfaces = address.Assign(staDevices);

    for (uint32_t i = 0; i < numClients; ++i)
    {
        PingHelper ping(apInterface.GetAddress(0));
        ping.SetAttribute("Interval", TimeValue(Seconds(pingInterval)));
        ping.SetAttribute("Size",     UintegerValue(1024));

        ApplicationContainer pingApp = ping.Install(staNodes.Get(i));
        pingApp.Start(Seconds(1.0));
        pingApp.Stop(Seconds(simTime - 1.0));

        totalPings += (uint32_t)((simTime - 2.0) / pingInterval);
    }

    Config::Connect("/NodeList/*/ApplicationList/*/$ns3::Ping/Rtt",
                    MakeCallback(&PingRtt));

    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    PrintStatistics(numClients, outputFile);

    Simulator::Destroy();

    return 0;
}
