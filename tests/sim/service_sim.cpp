// The real service, start to finish, against a simulated adapter, television,
// Windows, tray, and person. Nothing in CecService.cpp is copied or changed: it
// is included whole, and sim_shim.h points it away from this PC.
//
//   service_sim                  every scenario, one process each
//   service_sim <name>           one scenario, with the log if it fails
//   service_sim fuzz <seed>      random use, checked against what should be true
#include "../../CecService/CecService.cpp"

#undef milliseconds
#include "sim_world.h"

extern LPHANDLER_FUNCTION_EX g_simHandler;
extern std::atomic<DWORD> g_simState;
extern bool g_simModernStandby;
void SimSetTickBase(DWORD base);
void SimDropHive();

using sim::world;

namespace {

int g_failures = 0;
std::vector<std::string> g_problems;

void Check(bool ok, const std::string& what) {
    printf("  %s  %s\n", ok ? "pass" : "FAIL", what.c_str());
    if (!ok) { ++g_failures; world.Note("FAILED: %s", what.c_str()); }
}

// ------------------------------------------------- Windows, a tray, a person

class Pc {
public:
    bool tray = true;
    bool asleep = false;
    DWORD screen = 1;
    DWORD lastInput = 0;
    // How long after the screen changes the service hears of it, and the tray.
    DWORD serviceNoticeMs = 5;
    DWORD trayNoticeMs = 5;

    void Boot() {
        lastInput = SimTick();
        main_ = std::thread([] { ServiceMain(0, nullptr); });
        while (g_simState != SERVICE_RUNNING) SimSleep(50);
        // The display thread exists only once the name has been re-asserted.
        while (!g_displayThread) SimSleep(50);
        SimSleep(200);
        trayThread_ = std::thread([this] { TrayLoop(); });
        world.Note("service up");
    }
    void Shutdown() {
        stop_ = true;
        if (trayThread_.joinable()) trayThread_.join();
        if (g_simState == SERVICE_RUNNING) g_simHandler(SERVICE_CONTROL_STOP, 0, nullptr, nullptr);
        if (main_.joinable()) main_.join();
    }

    void Screen(DWORD state) {
        if (screen == state) return;
        screen = state;
        world.Note("windows: screen %s", state == 1 ? "ON" : state == 0 ? "OFF" : "dim");
        std::lock_guard<std::mutex> guard(trayMutex_);
        trayAt_ = SimTick() + trayNoticeMs;
        trayState_ = state;
        trayDue_ = true;
        if (serviceNoticeMs < 20) {
            Tell(state);
        } else {
            std::thread([this, state] { SimSleep(serviceNoticeMs); Tell(state); }).detach();
        }
    }
    void Input() {
        lastInput = SimTick();
        world.Note("person: input");
        if (!asleep && screen != 1) Screen(1);
    }
    void Suspend() {
        world.Note("windows: suspend");
        const DWORD start = SimTick();
        g_simHandler(SERVICE_CONTROL_POWEREVENT, PBT_APMSUSPEND, nullptr, nullptr);
        suspendTook = SimTick() - start;
        asleep = true;
        screen = 0;
        std::lock_guard<std::mutex> guard(trayMutex_);
        trayOff_ = SimTick() | 1;
        watching_ = 0;
        trayDue_ = false;
    }
    void Resume(bool person) {
        asleep = false;
        world.Note("windows: resume%s", person ? " by a person" : "");
        g_simHandler(SERVICE_CONTROL_POWEREVENT, PBT_APMRESUMEAUTOMATIC, nullptr, nullptr);
        if (person) {
            lastInput = SimTick();
            g_simHandler(SERVICE_CONTROL_POWEREVENT, PBT_APMRESUMESUSPEND, nullptr, nullptr);
            Screen(1);
        }
    }
    void Cable(bool in) {
        world.SetCable(in);
        world.Note("cable %s", in ? "in" : "out");
        DEV_BROADCAST_DEVICEINTERFACE_W d = {sizeof(d)};
        d.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        g_simHandler(SERVICE_CONTROL_DEVICEEVENT,
                     in ? DBT_DEVICEARRIVAL : DBT_DEVICEREMOVECOMPLETE, &d, nullptr);
    }
    std::string Command(const std::string& request) {
        std::lock_guard<std::mutex> guard(pipe_);   // the pipe serves one at a time
        world.Note("tray -> %s", request.c_str());
        const std::string reply = HandlePipeRequest(request);
        return reply;
    }
    DWORD suspendTook = 0;

private:
    std::thread main_, trayThread_;
    std::mutex pipe_, trayMutex_;
    std::atomic<bool> stop_{false};
    bool trayDue_ = false;
    DWORD trayAt_ = 0, trayState_ = 1, trayOff_ = 0, watching_ = 0;

    void Tell(DWORD state) {
        BYTE raw[sizeof(POWERBROADCAST_SETTING) + 8] = {};
        auto* s = reinterpret_cast<POWERBROADCAST_SETTING*>(raw);
        s->PowerSetting = kGuidConsoleDisplayState;
        s->DataLength = sizeof(DWORD);
        memcpy(s->Data, &state, sizeof(state));
        g_simHandler(SERVICE_CONTROL_POWEREVENT, PBT_POWERSETTINGCHANGE, s, nullptr);
    }
    // CecTray's WatchForInput, CheckForInput, and StopWatchingForInput.
    void TrayLoop() {
        while (!stop_) {
            SimSleep(50);
            if (!tray || asleep) continue;
            std::string send, second;
            {
                std::lock_guard<std::mutex> guard(trayMutex_);
                const DWORD now = SimTick();
                if (trayDue_ && static_cast<LONG>(now - trayAt_) >= 0) {
                    trayDue_ = false;
                    if (trayState_ == 1) {
                        send = "CMD screen-on " + std::to_string(now - lastInput) + " " +
                               (trayOff_ ? std::to_string(now - trayOff_) : "-");
                        watching_ = now | 1;
                        nextLook_ = now + 250;
                    } else if (trayState_ == 0) {
                        if (watching_) send = "CMD input-watch-ended";
                        watching_ = 0;
                        trayOff_ = now | 1;
                    }
                } else if (watching_ && static_cast<LONG>(now - nextLook_) >= 0) {
                    const DWORD from = trayOff_ ? trayOff_ : watching_;
                    if (now - lastInput < 1500 || static_cast<LONG>(lastInput - from) >= 0) {
                        send = "CMD user-active " + std::to_string(now - lastInput);
                        watching_ = 0;
                    } else if (now - watching_ > 30 * 60 * 1000) {
                        send = "CMD input-watch-ended";
                        watching_ = 0;
                    } else {
                        nextLook_ = now + (now - watching_ > 15000 ? 5000 : 250);
                    }
                }
            }
            if (!send.empty()) Command(send);
        }
    }
    DWORD nextLook_ = 0;
};

Pc pc;

bool WaitFor(const std::function<bool()>& what, DWORD ms) {
    const DWORD start = SimTick();
    while (SimTick() - start < ms) {
        if (what()) return true;
        SimSleep(50);
    }
    return what();
}
bool TvOn(DWORD ms) { return WaitFor([] { world.Update(); return world.power == sim::Power::On; }, ms); }
bool TvOff(DWORD ms) { return WaitFor([] { world.Update(); return world.power == sim::Power::Off; }, ms); }
bool StaysOff(DWORD ms) { return !WaitFor([] { return world.TvIsOn(); }, ms); }

void Start() { pc.Boot(); TvOn(10000); SimSleep(15000); }   // past the set's lockout

// ---------------------------------------------------------------- scenarios

void ScreenFollows() {
    Start();
    Check(TvOn(1), "the TV is on after the service starts");
    pc.Screen(0);
    Check(TvOff(15000), "screen off: the TV goes off");
    SimSleep(60000);
    pc.Input();
    Check(TvOn(15000), "a minute later a key is pressed: the TV comes on");
    Check(world.standbyWhileOff == 0, "never a <Standby> to a TV that was off");
}
// 2026-12-21 23:39:00: the mouse moved as the screen went off.
void QuickInput(DWORD after) {
    Start();
    pc.Screen(0);
    SimSleep(after);
    pc.Input();
    SimSleep(20000);
    Check(world.TvIsOn(), "input " + std::to_string(after) + "ms after the screen went off: the TV is on 20s later");
    Check(world.standbyWhileOff == 0, "never a <Standby> to a TV that was off");
}
// The tray's own notice of the screen can beat the service's.
void TrayFirst() {
    Start();
    pc.Screen(0);
    TvOff(15000);
    SimSleep(30000);
    pc.serviceNoticeMs = 900;
    pc.Input();
    Check(TvOn(15000), "the tray reports input before the service hears the screen is on: the TV comes on");
}
void SignalOnly() {
    Start();
    pc.Screen(0);
    TvOff(15000);
    SimSleep(5000);
    pc.Screen(1);    // the TV dropping its signal does this, with nobody there
    Check(StaysOff(20000), "the screen comes back by itself: the TV stays off");
    pc.Input();
    Check(TvOn(15000), "then somebody moves the mouse: the TV comes on");
}
void SleepWake() {
    Start();
    pc.Suspend();
    Check(TvOff(5000), "sleep: the TV goes off");
    Check(pc.suspendTook < 6000, "inside the time Windows allows (" + std::to_string(pc.suspendTook) + "ms)");
    SimSleep(30000);
    pc.Resume(true);
    Check(TvOn(15000), "woken by a person: the TV comes on");
    SimSleep(15000);
    pc.Suspend();
    TvOff(5000);
    SimSleep(30000);
    pc.Resume(false);
    Check(StaysOff(20000), "woken by itself: the TV stays off");
    Check(world.standbyWhileOff == 0, "never a <Standby> to a TV that was off");
}
// 2026-12-20 21:53: the TV went away and came back, then the PC slept.
void PortReplaced(bool samePort) {
    Start();
    pc.Cable(false);
    SimSleep(31000);
    if (!samePort) world.portId = 0x80061086;
    pc.Cable(true);
    SimSleep(25000);
    pc.Suspend();
    Check(TvOff(9000), samePort ? "cable out and in on the same port, then sleep: the TV goes off"
                                : "cable back under another port id, then sleep: the TV goes off");
}
void PortReplacedCommand() {
    Start();
    pc.Cable(false);
    SimSleep(20000);
    world.portId = 0x80061086;
    pc.Cable(true);
    SimSleep(25000);
    const std::string reply = pc.Command("CMD tv-standby");
    Check(reply.rfind("OK", 0) == 0 && TvOff(6000), "Turn TV off after the port changed: works (" + reply + ")");
}
// Another adapter in the same socket: same port, same address, and it has never
// been told who it is.
void AdapterSwapped() {
    Start();
    pc.Cable(false);
    SimSleep(8000);
    pc.Cable(true);
    SimSleep(12000);
    const int before = world.CountSent(0x47);
    world.Queue({0x04, 0x46});
    SimSleep(3000);
    Check(world.CountSent(0x47) > before, "a new adapter in the same port: the TV's question is answered");
    const std::string reply = pc.Command("CMD tv-standby");
    Check(TvOff(6000), "and Turn TV off works (" + reply + ")");
}
// The TV's signal drops while the service is still asking whether it is off.
void SignalDuringVerify() {
    world.model.answersPower = false;   // so the asking runs its full ten seconds
    Start();
    pc.Screen(0);
    SimSleep(3500);
    pc.Screen(1);
    TvOff(6000);
    Check(StaysOff(25000), "the TV's own signal lights the screen during the check: the TV stays off");
}
// The frame arrived but the adapter never said so.
void LostStatus() {
    Start();
    world.faults.lostStatusPercent = 100;
    pc.Suspend();
    world.faults.lostStatusPercent = 0;
    SimSleep(5000);
    Check(world.standbyWhileOff == 0 && world.standbyHeard <= 1,
          "sleep with no transmit status: <Standby> reached the TV " + std::to_string(world.standbyHeard) + " time(s)");
    Check(TvOff(1000), "and the TV is off");
}
void Shutdown(bool restart);
void RemoteKeysDuringQuestion() {
    world.model.answersPower = false;   // so the question is out for a while
    Start();
    // A press, then a release that lands while a question to the TV is out.
    GoRemoteHot();
    SimSleep(1000);
    world.Queue({0x04, 0x44, 0x01}, 5);
    SimSleep(400);
    const std::string first = DrainRemoteKeys();
    // Let go while a question to the TV is out, and pressed again after it.
    std::thread asking([] { g_session.TvIsAwake(); });
    SimSleep(110);
    world.Queue({0x04, 0x45}, 5);
    asking.join();
    SimSleep(80);
    world.Queue({0x04, 0x44, 0x01}, 5);
    SimSleep(700);
    const std::string second = DrainRemoteKeys();
    Check(second.find("01") != std::string::npos && second.find('R') == std::string::npos,
          "a new press after a release heard during a question is a press, not a repeat (" + first + " / " + second + ")");
}
void QuestionDuringQuestion() {
    Start();
    const int before = world.CountSent(0x47);
    world.Queue({0x04, 0x46}, 20);     // the TV asks our name as we ask its state
    g_session.TvIsAwake();
    SimSleep(3000);
    Check(world.CountSent(0x47) > before, "the TV asks our name while a question is out: it is answered");
}
// Pressing Sleep turns the screen off and suspends at nearly the same moment,
// and the set says "on" while it is still on its way down.
void SleepWithScreenOff(DWORD gap) {
    world.model.saysOnWhileGoing = true;
    world.model.offMs = 3000;
    Start();
    pc.Screen(0);
    SimSleep(gap);
    pc.Suspend();
    SimSleep(12000);
    Check(!world.TvIsOn(), "screen off and sleep " + std::to_string(gap) + "ms apart: the TV is off");
    Check(world.standbyHeard == 1, "and was told once (" + std::to_string(world.standbyHeard) + ")");
}
void TornClaim() {
    world.devices.push_back({8, 0x2000, "Apple TV"});
    Start();
    world.input = 0x2000;
    world.Queue({0x8F, 0x82}, 5);      // and no address
    SimSleep(3000);
    pc.Suspend();
    SimSleep(8000);
    Check(world.TvIsOn(), "sleep, after the Apple TV took the screen in a frame cut short: the TV is left alone");
}
void AnotherInput() {
    world.devices.push_back({8, 0x2000, "Apple TV"});
    Start();
    world.DeviceClaims(0);
    SimSleep(3000);
    pc.Screen(0);
    SimSleep(15000);
    Check(world.TvIsOn(), "screen off while the Apple TV is on screen: the TV is left alone");
    pc.Suspend();
    SimSleep(5000);
    Check(world.TvIsOn(), "and by a sleep too");
}
void ThreadedSettings() {
    // Words this Windows used, so the vectors are not empty.
    WriteWideText(L"ShutdownWordRestart", L"Neustart\nNeu starten\nReiniciar el equipo ahora");
    WriteWideText(L"ShutdownWordPowerOff", L"Ausschalten\nHerunterfahren des Computers\nApagar");
    std::atomic<bool> stop{false};
    std::atomic<long> rounds{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 16; ++i) threads.emplace_back([&] { while (!stop) { LoadSettings(); ++rounds; } });
    SimSleep(100000);
    stop = true;
    for (auto& t : threads) t.join();
    printf("  info  %ld rounds, %zu words\n", rounds.load(), g_shutdownWords.restart.size());
    Check(true, "settings read from several threads at once: still running");
}
void SilentClient() {
    Start();
    const std::wstring name = std::wstring(cec::kPipeName) + L"-sim" + std::to_wstring(GetCurrentProcessId());
    HANDLE quiet = CreateFileW(cec::kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(quiet != INVALID_HANDLE_VALUE, "a client connects and says nothing");
    SimSleep(60000);
    const BOOL free = WaitNamedPipeW(name.c_str(), 1000);
    Check(free != FALSE, "a minute later the pipe serves somebody else");
    CloseHandle(quiet);
}
void NackedStandby() {
    Start();
    world.faults.nackPercent = 100;
    std::thread([] { SimSleep(1200); world.faults.nackPercent = 0; }).detach();
    pc.Suspend();
    SimSleep(5000);
    printf("  info  <Standby> reached the TV %d time(s), %d while off\n", world.standbyHeard, world.standbyWhileOff);
}

// --------------------------------------------------------------------- fuzz

unsigned Next(unsigned& s, unsigned n) { s = s * 1103515245u + 12345u; return (s >> 16) % n; }

void Fuzz(unsigned seed) {
    unsigned s = seed * 2654435761u + 7;
    world.seed = seed;
    if (Next(s, 4) == 0) SimSetTickBase(0xFFFFFFFF - 200000);   // the tick count wraps
    world.model.standbyToggles = Next(s, 3) != 0;
    world.model.saysOnWhileGoing = Next(s, 2) != 0;
    world.model.offMs = 500 + Next(s, 3500);
    world.model.onMs = 1000 + Next(s, 5000);
    world.model.ignoresWakeWhileGoingOff = Next(s, 2) != 0;
    // The one set known to treat <Standby> as a toggle answers while it is off,
    // and says so. One that did both, toggled and said nothing, would leave the
    // service nothing to go on.
    world.model.answersPower = world.model.standbyToggles || Next(s, 3) != 0;
    world.model.standbyLockoutMs = Next(s, 2) ? 10000 : 0;
    if (Next(s, 2)) world.devices.push_back({8, 0x2000, "Apple TV"});
    if (Next(s, 3) == 0) world.devices.push_back({5, 0x3000, "Soundbar"});
    if (Next(s, 3) == 0) world.devices.push_back({11, 0x4000, "OFFICE", true});
    Start();
    if (Next(s, 2)) world.faults.tornPercent = Next(s, 10);
    if (Next(s, 2)) world.faults.nackPercent = Next(s, 6);
    if (Next(s, 3) == 0) world.faults.lostStatusPercent = Next(s, 4);
    if (Next(s, 3) == 0) world.faults.readFailPercent = Next(s, 2);
    // The TV should be on when the screen is and a person made it so; off when
    // the PC slept or its screen went off while it was showing this PC.
    for (int step = 0; step < 10; ++step) {
        const int heard = world.standbyWhileOff;
        const bool ours = world.input == world.edidAddress;
        const bool wasOn = world.TvIsOn();
        const unsigned what = Next(s, 8);
        std::string name;
        int expect = -1;   // 1 on, 0 off, -1 either
        SimSleep(12000);   // people do not flick a TV on and off all day
        if (pc.asleep) {
            const bool person = Next(s, 4) != 0;
            pc.Resume(person);
            name = person ? "woken by a person" : "woken by itself";
            if (person) expect = 1; else if (!wasOn) expect = 0;
        } else if (what < 3) {
            if (pc.screen != 1) { pc.Input(); name = "input wakes the screen"; expect = 1; }
            else {
                pc.Screen(0);
                name = "screen off";
                if (ours && wasOn) expect = 0;
                if (Next(s, 2)) {
                    const DWORD after = 50 + Next(s, 6000);
                    SimSleep(after);
                    pc.Input();
                    name = "screen off, input " + std::to_string(after) + "ms later";
                    if (wasOn) expect = 1;
                }
            }
        } else if (what < 5) {
            if (Next(s, 3) == 0) { pc.Screen(0); SimSleep(50 + Next(s, 3000)); }
            if (ours && wasOn && !g_wakePending) expect = 0;
            pc.Suspend();
            name = "sleep";
        } else if (what == 5 && !world.devices.empty()) {
            world.DeviceClaims(0); name = "a device takes the screen";
        } else if (what == 6) {
            pc.Cable(false); SimSleep(3000 + Next(s, 20000));
            if (Next(s, 2)) world.portId ^= 4;
            pc.Cable(true); name = "cable out and in";
        } else {
            pc.Command("CMD tv-on"); name = "tv-on"; expect = 1;
        }
        world.Note("step %d: %s", step, name.c_str());
        SimSleep(25000);
        world.Update();
        const bool on = world.TvIsOn();
        if (expect >= 0 && on != (expect == 1)) {
            Check(false, "seed " + std::to_string(seed) + " step " + std::to_string(step) + ", " + name + ": the TV is " + (on ? "on" : "off"));
            break;
        }
        if (world.model.standbyToggles && world.standbyWhileOff > heard) {
            Check(false, "seed " + std::to_string(seed) + " step " + std::to_string(step) + ", " + name + ": <Standby> reached a TV already off");
            break;
        }
    }
}

// The same idea from other angles: no tray, slow notices, the TV's own remote,
// a set that refuses <Standby>, sleep and wake in quick succession, and a PC
// whose sleep is only ever the screen going off.
void FuzzMore(unsigned seed) {
    unsigned s = seed * 2246822519u + 13;
    world.seed = seed;
    pc.tray = Next(s, 4) != 0;
    pc.serviceNoticeMs = Next(s, 3) ? 5 : 100 + Next(s, 900);
    pc.trayNoticeMs = Next(s, 3) ? 5 : 100 + Next(s, 900);
    g_simModernStandby = Next(s, 4) == 0;
    const bool modern = g_simModernStandby;
    world.model.standbyToggles = Next(s, 3) != 0;
    world.model.refusesStandby = Next(s, 6) == 0;
    world.model.saysOnWhileGoing = Next(s, 2) != 0;
    world.model.offMs = 500 + Next(s, 3500);
    world.model.onMs = 1000 + Next(s, 5000);
    world.model.answersPower = world.model.refusesStandby ||
                               world.model.standbyToggles || Next(s, 3) != 0;
    world.model.standbyLockoutMs = Next(s, 2) ? 10000 : 0;
    if (Next(s, 2)) world.devices.push_back({8, 0x2000, "Apple TV"});
    if (Next(s, 2)) world.devices.push_back({5, 0x3000, "Soundbar"});
    if (Next(s, 2)) world.devices.push_back({11, 0x4000, "OFFICE", true});
    // Somebody already on the address this PC likes best.
    if (Next(s, 3) == 0) world.devices.push_back({4, 0x1200, "Stick"});
    Start();
    if (Next(s, 2)) world.faults.tornPercent = Next(s, 10);
    if (Next(s, 2)) world.faults.nackPercent = Next(s, 5);
    bool offByHand = false;
    for (int step = 0; step < 10; ++step) {
        const int heard = world.standbyWhileOff;
        SimSleep(14000);
        const bool ours = world.input == world.edidAddress;
        const bool wasOn = world.TvIsOn();
        const unsigned what = Next(s, 9);
        std::string name;
        int expect = -1;
        if (pc.asleep) {
            const bool person = Next(s, 3) != 0;
            pc.Resume(person);
            name = person ? "woken by a person" : "woken by itself";
            expect = person ? 1 : wasOn ? -1 : 0;
            if (person) offByHand = false;
        } else if (what < 2) {
            const bool owned = DisplayOwnsStandby() || g_wakePending;
            if (pc.screen != 1) {
                pc.Input(); name = "input wakes the screen";
                expect = wasOn ? 1 : owned ? 1 : offByHand ? 0 : -1;
                if (modern) expect = wasOn || owned ? 1 : -1;
            } else {
                pc.Screen(0); name = "screen off";
                expect = !wasOn ? 0 : ours ? 0 : 1;
            }
        } else if (what < 4 && !modern) {
            // Left as it is when nobody has used the PC since it woke.
            expect = !wasOn ? 0 : g_wakePending ? 1 : ours ? 0 : 1;
            pc.Suspend(); name = "sleep";
            if (Next(s, 3) == 0) {
                const DWORD after = 300 + Next(s, 5000);
                SimSleep(after);
                pc.Resume(true);
                name = "sleep, woken by a person " + std::to_string(after) + "ms later";
                expect = 1;
                offByHand = false;
            }
        } else if (what == 4) {
            world.RemoteTurnsTvOff(); name = "TV remote: off"; expect = 0; offByHand = true;
        } else if (what == 5) {
            world.RemoteTurnsTvOn(); name = "TV remote: on"; expect = 1; offByHand = false;
        } else if (what == 6 && !world.devices.empty()) {
            world.DeviceClaims(0); name = "a device takes the screen"; expect = 1; offByHand = false;
        } else if (what == 7) {
            pc.Command("CMD tv-on"); name = "tv-on"; expect = 1; offByHand = false;
        } else {
            pc.Command("CMD tv-standby"); name = "tv-standby"; expect = 0; offByHand = true;
        }
        world.Note("step %d: %s", step, name.c_str());
        SimSleep(25000);
        const bool on = world.TvIsOn();
        const std::string where = "seed " + std::to_string(seed) + " step " + std::to_string(step) + ", " + name;
        if (expect >= 0 && on != (expect == 1)) {
            Check(false, where + ": the TV is " + (on ? "on" : "off"));
            break;
        }
        if (world.model.standbyToggles && world.standbyWhileOff > heard) {
            Check(false, where + ": <Standby> reached a TV already off");
            break;
        }
        if (g_simState != SERVICE_RUNNING) { Check(false, where + ": the service stopped"); break; }
    }
}

struct Scenario { const char* name; std::function<void()> run; };
const std::vector<Scenario>& Scenarios() {
    static const std::vector<Scenario> all = {
        {"screen_follows", ScreenFollows},
        {"quick_input_300", [] { QuickInput(300); }},
        {"quick_input_1200", [] { QuickInput(1200); }},
        {"quick_input_2500", [] { QuickInput(2500); }},
        {"quick_input_4000", [] { QuickInput(4000); }},
        {"tray_first", TrayFirst},
        {"signal_only", SignalOnly},
        {"sleep_wake", SleepWake},
        {"port_same", [] { PortReplaced(true); }},
        {"port_replaced", [] { PortReplaced(false); }},
        {"port_command", PortReplacedCommand},
        {"adapter_swapped", AdapterSwapped},
        {"signal_during_verify", SignalDuringVerify},
        {"lost_status", LostStatus},
        {"nacked_standby", NackedStandby},
        {"key_release", RemoteKeysDuringQuestion},
        {"name_question", QuestionDuringQuestion},
        {"another_input", AnotherInput},
        {"torn_claim", TornClaim},
        {"sleep_screen_0", [] { SleepWithScreenOff(0); }},
        {"sleep_screen_300", [] { SleepWithScreenOff(300); }},
        {"sleep_screen_900", [] { SleepWithScreenOff(900); }},
        {"sleep_screen_1500", [] { SleepWithScreenOff(1500); }},
        {"sleep_screen_2500", [] { SleepWithScreenOff(2500); }},
        {"settings_threads", ThreadedSettings},
        {"silent_client", SilentClient},
    };
    return all;
}

bool g_quiet = false;
int RunOne(const std::string& name, unsigned seed) {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring folder = std::wstring(temp) + L"cecsim-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(), nullptr);
    SetEnvironmentVariableW(L"ProgramData", folder.c_str());
    // The installer makes the key; everything after only opens it.
    HKEY settings = nullptr;
    RegCreateKeyExW(HKEY_LOCAL_MACHINE, kSettingsKey, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &settings, nullptr);
    RegCloseKey(settings);
    if (!settings) { printf("  FAIL  the simulator has no registry key of its own\n"); return 1; }
    WriteFlag(L"LogCecTraffic", true);
    if (name == "fuzz") {
        Fuzz(seed);
    } else if (name == "fuzz2") {
        FuzzMore(seed);
    } else {
        for (const Scenario& one : Scenarios()) if (name == one.name) one.run();
    }
    const bool started = g_simState != 0;
    if (started) pc.Shutdown();
    if (g_failures) {
        printf("---- what happened\n");
        for (const std::string& line : world.trace) printf("%s\n", line.c_str());
        printf("---- service log\n");
        if (FILE* f = _wfopen(LogPath().c_str(), L"rb")) {
            char line[512];
            while (fgets(line, sizeof(line), f)) printf("%s", line);
            fclose(f);
        }
    }
    DeleteFileW(LogPath().c_str());
    RemoveDirectoryW((folder + L"\\CecService").c_str());
    RemoveDirectoryW(folder.c_str());
    SimDropHive();
    fflush(stdout);
    return g_failures ? 1 : 0;
}

}  // namespace

#undef wmain
int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        for (const Scenario& one : Scenarios()) printf("%s\n", one.name);
        return 0;
    }
    std::string name;
    for (const wchar_t* c = argv[1]; *c; ++c) name += static_cast<char>(*c);
    return RunOne(name, argc > 2 ? static_cast<unsigned>(_wtoi(argv[2])) : 1);
}
