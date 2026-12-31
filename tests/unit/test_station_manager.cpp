// Access point selection, connection, roaming, scans and recovery
// (REQ-ESP32-COMMON §2 and §4.1) against a simulated radio.
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "opengate/station_manager.h"
#include "simulated_esp32.h"

namespace {

using namespace opengate;
using namespace opengate::testing;

const std::vector<WifiCandidate> kSites{{"Gate", "gate-password"}, {"Office", "office-password"}};

std::vector<std::string> order(const std::vector<WifiTarget>& targets) {
  std::vector<std::string> out;
  for (const WifiTarget& target : targets) {
    out.push_back(target.ssid + (target.bssid ? "/" + bssid_text(*target.bssid).substr(15) : ""));
  }
  return out;
}

ScannedAp ap(const std::string& ssid, std::uint8_t id, int rssi,
             WifiSecurity security = WifiSecurity::Wpa2) {
  return ScannedAp{ssid, bssid(id), rssi, 6, security};
}

// --- ranking -----------------------------------------------------------------

TEST(WifiRanking, StrongestFirstAcrossAndWithinNetworks) {
  const std::vector<ScannedAp> scan{ap("Gate", 1, -70), ap("Other", 2, -30), ap("Office", 3, -60),
                                    ap("Gate", 4, -50), ap("Gate", 5, -80)};
  const std::vector<WifiTarget> targets = rank_wifi_targets(kSites, scan);
  EXPECT_EQ(order(targets), (std::vector<std::string>{"Gate/04", "Office/03", "Gate/01", "Gate/05"}));
  EXPECT_EQ(targets[1].password, "office-password");
  EXPECT_EQ(targets[1].channel, 6);
}

TEST(WifiRanking, CandidateOrderBreaksTies) {
  const std::vector<ScannedAp> scan{ap("Office", 1, -60), ap("Gate", 2, -60)};
  EXPECT_EQ(order(rank_wifi_targets(kSites, scan)),
            (std::vector<std::string>{"Gate/02", "Office/01"}));
}

TEST(WifiRanking, NetworksNotSeenAreTriedLastInTheirOrder) {
  EXPECT_EQ(order(rank_wifi_targets(kSites, {})), (std::vector<std::string>{"Gate", "Office"}));
  EXPECT_EQ(order(rank_wifi_targets(kSites, {ap("Office", 1, -85)})),
            (std::vector<std::string>{"Office/01", "Gate"}));
  EXPECT_EQ(order(rank_wifi_targets(kSites, {ap("", 1, -40), ap("Other", 2, -40)})),
            (std::vector<std::string>{"Gate", "Office"}))
      << "hidden and foreign networks are no match";
}

TEST(WifiRanking, ANetworkWithoutWpa2IsNoMatch) {
  for (const WifiSecurity security : {WifiSecurity::Open, WifiSecurity::Wep, WifiSecurity::Wpa,
                                      WifiSecurity::Enterprise, WifiSecurity::Unknown}) {
    EXPECT_EQ(order(rank_wifi_targets({kSites[0]}, {ap("Gate", 1, -30, security)})),
              std::vector<std::string>{"Gate"})
        << wifi_security_name(security);
  }
  EXPECT_EQ(order(rank_wifi_targets({kSites[0]}, {ap("Gate", 1, -30, WifiSecurity::Wpa3)})),
            std::vector<std::string>{"Gate/01"});
}

TEST(WifiRanking, RoamsOnlyFromTenDecibels) {
  const auto choice = [](int other, int current_in_scan, int link) {
    std::vector<ScannedAp> scan{ap("Office", 2, other)};
    if (current_in_scan != 0) {
      scan.push_back(ap("Gate", 1, current_in_scan));
    }
    return choose_roaming_target(kSites, scan, bssid(1), link).has_value();
  };
  EXPECT_TRUE(choice(-60, -70, -70));
  EXPECT_FALSE(choice(-61, -70, -70));
  EXPECT_FALSE(choice(-60, -69, -80)) << "the scan's own value counts";
  EXPECT_TRUE(choice(-60, 0, -70)) << "without one, the link's";
  EXPECT_FALSE(choose_roaming_target(kSites, {ap("Other", 2, -10), ap("Gate", 1, -70)}, bssid(1),
                                     -70)
                   .has_value())
      << "not a configured network";
  EXPECT_FALSE(choose_roaming_target(kSites, {}, bssid(1), -70).has_value());
}

// --- the manager -------------------------------------------------------------

struct Fixture {
  Fixture() : radio(clock), manager(radio) {}
  void start(const std::vector<WifiCandidate>& candidates = kSites) {
    manager.begin_station(candidates, "OpenGate-TEST", "ap-password", clock.now);
  }
  void step(std::uint64_t ms = 10) {
    clock.now += ms;
    manager.poll(clock.now, idle, admin);
    // Never both networks once the node counts as online.
    EXPECT_FALSE(manager.online() && radio.ap_on);
  }
  void run(std::uint64_t ms) {
    for (const std::uint64_t end = clock.now + ms; clock.now < end;) {
      step();
    }
  }
  bool run_until_online(std::uint64_t limit_ms) {
    for (const std::uint64_t end = clock.now + limit_ms; clock.now < end;) {
      step();
      if (manager.online()) {
        return true;
      }
    }
    return false;
  }

  FakeMonotonicClock clock;
  SimulatedRadio radio;
  StationManager manager;
  bool idle = true;
  bool admin = false;
};

TEST(StationManager, ConnectsToTheStrongestConfiguredAccessPoint) {
  Fixture f;
  f.radio.add("Gate", 1, -75, "gate-password");
  f.radio.add("Gate", 2, -55, "gate-password");
  f.radio.add("Cafe", 3, -20, "", WifiSecurity::Open);
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  EXPECT_EQ(f.manager.link().bssid, bssid(2));
  EXPECT_EQ(f.manager.link().ip, "192.168.50.21");
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  EXPECT_EQ(f.radio.ap_starts, 0);
}

TEST(StationManager, WalksThroughTheCandidatesWhenOneRefuses) {
  Fixture f;
  f.radio.add("Gate", 1, -40, "changed-password");
  f.radio.add("Gate", 2, -50, "gate-password").hands_out_address = false;
  f.radio.add("Office", 3, -80, "office-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(30000));
  EXPECT_EQ(order(f.radio.attempts),
            (std::vector<std::string>{"Gate/01", "Gate/02", "Office/03"}));
  EXPECT_EQ(f.manager.counters().failed_attempts, 2u);
}

TEST(StationManager, ReachesAHiddenNetworkThroughTheFallback) {
  Fixture f;
  f.radio.add("Gate", 1, -40, "gate-password");
  f.radio.refuse_scans = true;  // the scan shows nothing at all
  f.start();
  ASSERT_TRUE(f.run_until_online(5000));
  EXPECT_FALSE(f.radio.attempts[0].bssid.has_value());
}

TEST(StationManager, AHangingScanDoesNotStopTheRound) {
  Fixture f;
  f.radio.add("Gate", 1, -40, "gate-password");
  f.radio.hang_scans = true;
  f.start();
  ASSERT_TRUE(f.run_until_online(20000));
  EXPECT_EQ(f.radio.scans_cancelled, 1);
}

TEST(StationManager, RestartsTheRadioWithBackoffAfterAFailedRound) {
  Fixture f;
  f.start({kSites[0]});
  f.run(60000);
  EXPECT_EQ(f.manager.mode(), WifiMode::Station);
  const int early = f.radio.restarts;
  // Rounds of about 3 s with pauses of 1, 2, 4, 8, 16 s.
  EXPECT_GE(early, 4);
  EXPECT_LE(early, 7);
  f.radio.add("Gate", 1, -60, "gate-password");
  EXPECT_TRUE(f.run_until_online(40000));
}

TEST(StationManager, ReconnectsAtOnceAfterALoss) {
  Fixture f;
  f.radio.add("Gate", 1, -40, "gate-password");
  f.radio.add("Gate", 2, -60, "gate-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  f.radio.remove(1);
  f.step();
  EXPECT_FALSE(f.manager.online());
  ASSERT_TRUE(f.run_until_online(5000));
  EXPECT_EQ(f.manager.link().bssid, bssid(2));
  EXPECT_EQ(f.manager.counters().losses, 1u);
  EXPECT_EQ(f.radio.restarts, 0);
}

// --- roaming -----------------------------------------------------------------

TEST(StationManager, RoamsEvery120SecondsToAMuchStrongerAccessPoint) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  const std::uint64_t online_at = f.clock.now;
  f.radio.add("Gate", 2, -61, "gate-password");
  f.run(125000);
  EXPECT_EQ(f.manager.link().bssid, bssid(1)) << "9 dB is not enough";
  EXPECT_EQ(f.radio.scans_started, 2);
  f.radio.find(2)->scan.rssi_dbm = -60;
  while (f.clock.now < online_at + 239000) {
    f.step();
  }
  EXPECT_TRUE(f.manager.online());
  EXPECT_EQ(f.manager.link().bssid, bssid(1)) << "not before the interval has passed";
  f.run(10000);
  EXPECT_TRUE(f.manager.online());
  EXPECT_EQ(f.manager.link().bssid, bssid(2));
  EXPECT_EQ(f.manager.counters().roams, 1u);
  EXPECT_EQ(f.manager.counters().losses, 0u) << "a switch is not a loss";
}

TEST(StationManager, NeverScansOrSwitchesWhileTheRoleIsBusy) {
  Fixture f;
  f.radio.add("Gate", 1, -80, "gate-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  f.radio.add("Gate", 2, -40, "gate-password");
  f.idle = false;
  f.run(300000);
  EXPECT_EQ(f.radio.scans_started, 1) << "only the first connection's";
  f.idle = true;
  f.run(1000);
  EXPECT_EQ(f.radio.scans_started, 2) << "at the next idle moment";
  f.idle = false;  // a key press during the scan
  f.step();
  EXPECT_EQ(f.radio.scans_cancelled, 1);
  f.run(5000);
  EXPECT_EQ(f.manager.link().bssid, bssid(1));
  EXPECT_TRUE(f.manager.online());
  f.idle = true;
  f.run(6000);
  EXPECT_EQ(f.manager.link().bssid, bssid(2));
}

TEST(StationManager, AFailedSwitchFallsBackToAnotherAccessPoint) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  f.radio.add("Gate", 2, -40, "not-the-password");
  f.run(130000);
  EXPECT_TRUE(f.manager.online());
  EXPECT_EQ(f.manager.link().bssid, bssid(1));
}

// --- setup and recovery ------------------------------------------------------

TEST(StationManager, SetupIsAnAccessPointOnlyAndStillScans) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.manager.begin_setup("OpenGate-TEST", "12345678", f.clock.now);
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_EQ(f.radio.ap_ssid, "OpenGate-TEST");
  EXPECT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::Started);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Running);
  EXPECT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::AlreadyRunning);
  f.run(3000);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Done);
  ASSERT_EQ(f.manager.scan_report().aps.size(), 1u);
  f.run(600000);
  EXPECT_TRUE(f.radio.attempts.empty()) << "a scan never connects";
  EXPECT_TRUE(f.radio.ap_on);
}

TEST(StationManager, TriesAgainWhenTheAccessPointDoesNotStart) {
  Fixture f;
  f.radio.refuse_ap = true;
  f.manager.begin_setup("OpenGate-TEST", "12345678", f.clock.now);
  f.run(8000);
  EXPECT_FALSE(f.manager.ap_running());
  f.radio.refuse_ap = false;
  f.run(5100);
  EXPECT_TRUE(f.radio.ap_on);
}

TEST(StationManager, RecoveryAfterExactly120SecondsWithoutAnAddress) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password").hands_out_address = false;
  const std::uint64_t start = f.clock.now;
  f.start({kSites[0]});
  while (f.clock.now < start + 119990) {
    f.step();
  }
  EXPECT_EQ(f.manager.mode(), WifiMode::Station);
  EXPECT_FALSE(f.radio.ap_on);
  f.step();
  EXPECT_EQ(f.manager.mode(), WifiMode::Recovery) << "associated without an address counts as offline";
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_EQ(f.radio.ap_password, "ap-password");
}

TEST(StationManager, ALossStartsTheRecoveryTimeAgain) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.start({kSites[0]});
  ASSERT_TRUE(f.run_until_online(10000));
  f.run(1000000);
  const SimulatedRadio::Ap away = *f.radio.find(1);
  f.radio.remove(1);
  f.run(119000);
  EXPECT_EQ(f.manager.mode(), WifiMode::Station);
  f.radio.air.push_back(away);
  ASSERT_TRUE(f.run_until_online(40000) || f.manager.mode() == WifiMode::Recovery);
  f.run(70000);
  EXPECT_TRUE(f.manager.online());
}

TEST(StationManager, RecoveryEndsWithTheAccessPointOffBeforeTheNodeIsOnline) {
  Fixture f;
  f.radio.station_ip = "192.168.1.77";  // the site uses the setup network's range
  f.start({kSites[0]});
  f.run(125000);
  ASSERT_EQ(f.manager.mode(), WifiMode::Recovery);
  f.radio.add("Gate", 1, -70, "gate-password");
  ASSERT_TRUE(f.run_until_online(40000));  // step() checks the access point is off
  EXPECT_EQ(f.manager.mode(), WifiMode::Station);
  EXPECT_FALSE(f.radio.ap_on);
  EXPECT_EQ(f.manager.counters().recoveries, 1u);
}

TEST(StationManager, IsNotOnlineUntilTheRecoveryAccessPointIsConfirmedOff) {
  for (const char* station_ip : {"192.168.50.21", "192.168.1.77"}) {  // also the same subnet
    Fixture f;
    f.radio.station_ip = station_ip;
    f.start({kSites[0]});
    f.run(125000);
    ASSERT_EQ(f.manager.mode(), WifiMode::Recovery);
    f.radio.refuse_ap_stop = true;
    f.radio.add("Gate", 1, -70, "gate-password");
    while (!f.manager.closing_ap()) {
      f.step();
      ASSERT_LT(f.clock.now, 300000u);
    }
    const std::uint64_t since = f.clock.now;
    const int starts = f.radio.ap_starts;
    EXPECT_EQ(f.radio.ap_stops, 1);
    f.run(6500);  // tried again after 1 and 3 s
    EXPECT_EQ(f.radio.ap_stops, 3);
    EXPECT_FALSE(f.manager.online());
    EXPECT_EQ(f.manager.mode(), WifiMode::Recovery);
    EXPECT_TRUE(f.manager.link().has_ip) << "the station keeps its connection";
    f.radio.refuse_ap_stop = false;
    ASSERT_TRUE(f.run_until_online(1000)) << "with the attempt at 7 s";
    EXPECT_EQ(f.clock.now - since, 7000u);
    EXPECT_EQ(f.manager.mode(), WifiMode::Station);
    f.run(100000);
    EXPECT_TRUE(f.manager.online());
    EXPECT_EQ(f.manager.counters().connections, 1u);
    EXPECT_EQ(f.radio.ap_stops, 4);
    EXPECT_EQ(f.radio.ap_starts, starts) << "nobody switched it on again meanwhile";
  }
}

TEST(StationManager, AnAccessPointThatNeverStopsLeadsToARadioRestart) {
  Fixture f;
  f.start({kSites[0]});
  f.run(125000);
  f.radio.refuse_ap_stop = true;
  f.radio.add("Gate", 1, -70, "gate-password");
  const int restarts = f.radio.restarts;
  while (f.radio.restarts == restarts) {
    f.step();
    ASSERT_LT(f.clock.now, 300000u);
  }
  EXPECT_EQ(f.radio.ap_stops, 4);
  EXPECT_EQ(f.manager.mode(), WifiMode::Recovery);
  f.step();
  EXPECT_TRUE(f.radio.ap_on) << "recovery goes on, with its access point";
  EXPECT_FALSE(f.radio.link().has_ip);
  f.radio.refuse_ap_stop = false;
  EXPECT_TRUE(f.run_until_online(60000));
  EXPECT_EQ(f.manager.counters().connections, 1u);
}

TEST(StationManager, LosingTheStationWhileTheAccessPointStopsKeepsRecovery) {
  Fixture f;
  f.start({kSites[0]});
  f.run(125000);
  f.radio.refuse_ap_stop = true;
  f.radio.add("Gate", 1, -70, "gate-password");
  while (!f.manager.closing_ap()) {
    f.step();
    ASSERT_LT(f.clock.now, 300000u);
  }
  f.radio.ap_on = false;  // it did stop, but only now, together with the station
  f.radio.remove(1);
  f.run(1000);
  EXPECT_FALSE(f.manager.online());
  EXPECT_EQ(f.manager.mode(), WifiMode::Recovery);
  EXPECT_TRUE(f.radio.ap_on);
  EXPECT_EQ(f.manager.counters().connections, 0u);
}

TEST(StationManager, AnAddressThatIsGoneForAMomentKeepsTheAssociation) {
  Fixture f;
  SimulatedRadio::Ap& site = f.radio.add("Gate", 1, -70, "gate-password");
  f.start({kSites[0]});
  ASSERT_TRUE(f.run_until_online(10000));
  const int restarts = f.radio.restarts;
  site.hands_out_address = false;
  f.step();
  EXPECT_FALSE(f.manager.online());
  f.run(14000);
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  EXPECT_EQ(f.radio.restarts, restarts);
  site.hands_out_address = true;
  f.step();
  EXPECT_TRUE(f.manager.online());
  EXPECT_EQ(f.radio.attempts.size(), 1u);
  EXPECT_EQ(f.manager.counters().losses, 1u);

  site.hands_out_address = false;  // and now for good
  f.run(20000);
  EXPECT_GT(f.radio.restarts, restarts) << "after 15 s it starts over";
  f.run(105000);
  EXPECT_EQ(f.manager.mode(), WifiMode::Recovery);
}

TEST(StationManager, ALossIsSeenBeforeTheRadioIsUsedAgain) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.start({kSites[0]});
  ASSERT_TRUE(f.run_until_online(10000));
  ASSERT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::Started);
  int used = 0;
  f.radio.on_use = [&] { ++used; };
  f.radio.remove(1);
  f.step();
  EXPECT_FALSE(f.manager.online());
  EXPECT_EQ(used, 0);
  EXPECT_EQ(f.manager.counters().losses, 1u);
  f.step();
  EXPECT_GT(used, 0) << "the round starts in the next turn";
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Interrupted);
  f.radio.add("Gate", 2, -70, "gate-password");
  EXPECT_TRUE(f.run_until_online(20000));
}

TEST(StationManager, SomeoneUsingTheRecoveryPageIsNotInterrupted) {
  Fixture f;
  f.start({kSites[0]});
  f.run(125000);
  ASSERT_EQ(f.manager.mode(), WifiMode::Recovery);
  f.admin = true;
  f.run(20000);  // a round that had begun may end
  const std::size_t attempts = f.radio.attempts.size();
  const int restarts = f.radio.restarts;
  f.run(600000);
  EXPECT_EQ(f.radio.attempts.size(), attempts);
  EXPECT_EQ(f.radio.restarts, restarts);
  EXPECT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::Started);
  f.run(3000);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Done);
  f.admin = false;
  f.run(60000);
  EXPECT_GT(f.radio.attempts.size(), attempts);
}

TEST(StationManager, RecoveryRestartsTheRadioNowAndThenAndKeepsItsAccessPoint) {
  Fixture f;
  f.start({kSites[0]});
  f.run(125000);
  const int before = f.radio.restarts;
  f.run(1800000);
  EXPECT_GT(f.radio.restarts, before);
  EXPECT_LT(f.radio.restarts, before + 10);
  EXPECT_TRUE(f.radio.ap_on);
}

// --- scans for the web interface ---------------------------------------------

TEST(StationManager, AScanWhileConnectedKeepsTheConnection) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.radio.add("Gate", 2, -65, "gate-password");
  f.radio.add("", 3, -50, "");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  const std::size_t attempts = f.radio.attempts.size();
  ASSERT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::Started);
  f.run(3000);
  const ScanReport& report = f.manager.scan_report();
  ASSERT_EQ(report.state, ScanReport::State::Done);
  ASSERT_EQ(report.aps.size(), 3u);
  EXPECT_EQ(report.aps[0].rssi_dbm, -50);
  EXPECT_EQ(report.aps[2].rssi_dbm, -70);
  EXPECT_TRUE(f.manager.online());
  EXPECT_EQ(f.radio.attempts.size(), attempts);
}

TEST(StationManager, AScanIsRefusedOrStoppedWhenTheRoleIsBusy) {
  Fixture f;
  f.radio.add("Gate", 1, -70, "gate-password");
  f.start();
  ASSERT_TRUE(f.run_until_online(10000));
  EXPECT_EQ(f.manager.request_scan(f.clock.now, false), ScanRequest::Busy);
  EXPECT_EQ(f.manager.request_scan(f.clock.now, true), ScanRequest::Started);
  f.run(500);
  f.idle = false;
  f.step();
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Interrupted);
  EXPECT_EQ(f.radio.scans_cancelled, 1);
}

TEST(StationManager, AFailedScanAndAnEmptyOneAreReported) {
  Fixture f;
  f.manager.begin_setup("OpenGate-TEST", "12345678", f.clock.now);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Never);
  f.radio.refuse_scans = true;
  f.manager.request_scan(f.clock.now, true);
  f.run(100);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Failed);
  f.radio.refuse_scans = false;
  f.manager.request_scan(f.clock.now, true);
  f.run(3000);
  EXPECT_EQ(f.manager.scan_report().state, ScanReport::State::Done);
  EXPECT_TRUE(f.manager.scan_report().aps.empty());
}

}  // namespace
