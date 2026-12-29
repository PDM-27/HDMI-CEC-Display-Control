// When a press of a controller's Home button counts. Uses the real
// HomeButton.cpp, with a controller made of code, and time that passes only when
// the test says so.
#include "../CecTray/HomeButton.h"

#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;
static void Expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "pass" : "FAIL", what);
    if (!ok) ++failures;
}

static bool here[4];
static bool down[4];
static int asked[4];
static DWORD WINAPI Fake(DWORD place, XINPUT_STATE* state) {
    ++asked[place];
    if (!here[place]) return ERROR_DEVICE_NOT_CONNECTED;
    state->Gamepad.wButtons = static_cast<WORD>((down[place] ? 0x0400 : 0) | 0x1000);
    return ERROR_SUCCESS;
}

// Close to the tick count's wrap, which every case below then runs across.
static DWORD now = 0xFFFFF000;
static std::string told;
static int taps;
static void Told(const char* what, tray::PadKind, DWORD) {
    told += std::string(what) + " ";
    taps += std::string(what) == "tap";
}
static tray::HomeButton button(Told);
static int Pass(DWORD ms) {
    const int before = taps;
    for (DWORD t = 0; t < ms; t += 50) {
        now += 50;
        button.Look(now);
    }
    return taps - before;
}
static int Press(int place, DWORD ms) {
    down[place] = true;
    const int count = Pass(ms);
    down[place] = false;
    return count + Pass(50);
}

using tray::HomeState;
using tray::PadKind;
// One message with a single byte set, as long as the longest that controller has.
static HomeState Say(PadKind kind, size_t longest, BYTE number, size_t at, BYTE value,
                     BYTE second = 0) {
    std::vector<BYTE> message(longest);
    message[0] = number;
    message[1] = second;
    if (at) message[at] = value;
    return tray::HomeIn(kind, longest, message.data(), message.size());
}
static void Messages() {
    struct { const char* name; PadKind kind; size_t longest; BYTE number; size_t at; BYTE bit, second; } all[] = {
        {"PlayStation 4, cable", PadKind::Ps4, 64, 0x01, 7, 0x01, 0},
        {"PlayStation 4, Bluetooth, short", PadKind::Ps4, 547, 0x01, 7, 0x01, 0},
        {"PlayStation 4, Bluetooth, long", PadKind::Ps4, 547, 0x11, 9, 0x01, 0xC0},
        {"PlayStation 5, cable", PadKind::Ps5, 64, 0x01, 10, 0x01, 0},
        {"PlayStation 5, Bluetooth, short", PadKind::Ps5, 78, 0x01, 7, 0x01, 0},
        {"PlayStation 5, Bluetooth, long", PadKind::Ps5, 78, 0x31, 11, 0x01, 0},
        {"Switch, full", PadKind::Switch, 64, 0x30, 4, 0x10, 0},
        {"Switch, simple", PadKind::Switch, 362, 0x3F, 2, 0x10, 0},
        {"Steam, cable", PadKind::Steam, 54, 0x42, 4, 0x01, 0},
        {"Steam, Bluetooth", PadKind::Steam, 54, 0x45, 4, 0x01, 0},
    };
    for (const auto& one : all) {
        const BYTE others = static_cast<BYTE>(~one.bit);
        Expect(Say(one.kind, one.longest, one.number, one.at, one.bit, one.second) == HomeState::Down &&
               Say(one.kind, one.longest, one.number, one.at, others, one.second) == HomeState::Up,
               one.name);
    }
    Expect(Say(PadKind::Ps4, 547, 0x11, 9, 0x01, 0x40) == HomeState::NotSaid,
           "a PlayStation 4 message that is only sound says nothing");
    Expect(Say(PadKind::Steam, 54, 0x79, 0, 0, 1) == HomeState::Gone &&
           Say(PadKind::Steam, 54, 0x79, 0, 0, 2) == HomeState::NotSaid &&
           Say(PadKind::Steam, 54, 0x43, 4, 0x01) == HomeState::NotSaid,
           "a Steam receiver says when its controller leaves, and its battery is not a button");
    const BYTE cut[4] = {0x01, 0xFF, 0xFF, 0xFF};
    Expect(tray::HomeIn(PadKind::Ps5, 64, cut, sizeof(cut)) == HomeState::NotSaid &&
           tray::HomeIn(PadKind::Ps5, 64, cut, 0) == HomeState::NotSaid,
           "a message cut short is not read past its end");
    Expect(tray::KindOf(0x054C, 0x0CE6, 1, 5) == PadKind::Ps5 &&
           tray::KindOf(0x054C, 0x09CC, 1, 5) == PadKind::Ps4 &&
           tray::KindOf(0x057E, 0x2009, 1, 4) == PadKind::Switch &&
           tray::KindOf(0x28DE, 0x1304, 0xFF00, 1) == PadKind::Steam,
           "each controller is known by its IDs");
    Expect(tray::KindOf(0x28DE, 0x1304, 1, 2) == PadKind::None &&
           tray::KindOf(0x28DE, 0x11FF, 1, 5) == PadKind::None &&
           tray::KindOf(0x045E, 0x02FF, 1, 5) == PadKind::None &&
           tray::KindOf(0x054C, 0x0268, 1, 5) == PadKind::None,
           "a mouse, Steam's stand-in, Xbox, and an unknown one are left alone");
}

int main() {
    button.UseForTest(Fake);
    Pass(10000);
    Expect(asked[0] >= 4 && asked[0] <= 7, "with no controller, it looks every two seconds");

    here[0] = true;
    Expect(Pass(3000) == 0, "a controller connecting, and its other buttons, are not a tap");
    Expect(Press(0, 150) == 1, "a tap");
    Pass(2000);
    down[0] = true;
    Expect(Pass(300) == 0, "nothing while it is down");
    down[0] = false;
    Expect(Pass(100) == 1, "and once when it is let go");
    Pass(2000);
    Expect(Press(0, 3000) == 0, "held, it is not a tap");
    Pass(2000);

    down[0] = true;
    Pass(300);
    here[0] = false;
    Expect(Pass(3000) == 0, "the controller going away while held is not a tap");
    down[0] = false;
    here[0] = true;
    Expect(Pass(3000) == 0, "nor is it coming back");

    Press(0, 200);
    Expect(Press(0, 50) == 0, "a bounce straight after a tap is the same tap");
    Pass(1000);
    Expect(Press(0, 200) == 1 && Pass(1000) == 0 && Press(0, 200) == 1,
           "two taps a second apart are two");

    Pass(1000);
    here[1] = true;
    Pass(3000);
    down[0] = down[1] = true;
    Pass(200);
    down[0] = false;
    int count = Pass(100);
    down[1] = false;
    count += Pass(100);
    Expect(count == 1, "one press shown by two controllers is one tap");
    Pass(1000);
    Expect(Press(1, 200) == 1, "the second controller works by itself");

    std::printf("  told: %s\n", told.c_str());
    Expect(told == "connected tap tap hold gone connected tap repeat tap tap "
                   "connected tap repeat tap ",
           "and the log is told of each thing once");
    Messages();
    std::printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
    return failures ? 1 : 0;
}
