// When a press of the Xbox button counts. Uses the real XboxButton.cpp, with a
// controller made of code, and time that passes only when the test says so.
#include "../CecTray/XboxButton.h"

#include <cstdio>
#include <string>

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
static tray::XboxButton button;
static std::string told;
static int Pass(DWORD ms) {
    int taps = 0;
    for (DWORD t = 0; t < ms; t += 50) {
        now += 50;
        taps += button.Tick(now);
    }
    return taps;
}
static int Press(int place, DWORD ms) {
    down[place] = true;
    int taps = Pass(ms);
    down[place] = false;
    return taps + Pass(50);
}

int main() {
    button.UseForTest(Fake);
    button.TellMe([](const char* what, DWORD) { told += std::string(what) + " "; });
    Expect(button.Configure(nullptr, 1, false) && Pass(5000) == 0 && asked[0] == 0,
           "turned off, it never looks");
    Expect(button.Configure(nullptr, 1, true), "turned on");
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
    int taps = Pass(100);
    down[1] = false;
    taps += Pass(100);
    Expect(taps == 1, "one press shown by two controllers is one tap");
    Pass(1000);
    Expect(Press(1, 200) == 1, "the second controller works by itself");

    down[0] = true;
    Pass(200);
    button.Configure(nullptr, 1, false);
    down[0] = false;
    Expect(Pass(1000) == 0, "turned off during a press, nothing comes of it");

    std::printf("  told: %s\n", told.c_str());
    Expect(told == "connected tap tap hold gone connected tap repeat tap tap "
                   "connected tap repeat tap ",
           "and the log is told of each thing once");
    std::printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
    return failures ? 1 : 0;
}
