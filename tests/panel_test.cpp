// The volume slider, let go of while it is still moving.
//
// Uses the real VolumePanel.cpp. The panel is made on a desktop of its own that
// is never shown, so nothing appears on screen and no real mouse is involved:
// the messages a drag produces are sent to it directly.
#include <windows.h>
#include <windowsx.h>

#include <functional>
#include <string>
#include <vector>

// Built with "private" read as "public" throughout, panel included, so that the
// test can find the slider and see whether a drag is going on.
#include "../CecTray/VolumePanel.h"

#include <cstdio>

static int failures = 0;
static void Expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "pass" : "FAIL", what);
    if (!ok) ++failures;
}

static std::vector<std::string> sent;

static void Drag(tray::VolumePanel& panel, bool letGo) {
    sent.clear();
    panel.lastSendTick_ = 0;
    const RECT track = panel.SliderRect();
    const int y = (track.top + track.bottom) / 2;
    const int width = track.right - track.left;
    SendMessageW(panel.window_, WM_LBUTTONDOWN, MK_LBUTTON,
                 MAKELPARAM(track.left + width / 10, y));
    // Quicker than the panel sends levels, so the last of these is held back.
    for (int i = 2; i <= 7; ++i) {
        SendMessageW(panel.window_, WM_MOUSEMOVE, MK_LBUTTON,
                     MAKELPARAM(track.left + width * i / 10, y));
    }
    const int x = track.left + width * 8 / 10;
    if (letGo) {
        SendMessageW(panel.window_, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    } else {
        ReleaseCapture();   // what another window taking the mouse looks like
    }
}

static int LastLevel() {
    for (size_t i = sent.size(); i-- > 0;) {
        if (sent[i].rfind("set-volume ", 0) == 0) return atoi(sent[i].c_str() + 11);
    }
    return -1;
}
static int Count(const char* what) {
    int n = 0;
    for (const auto& one : sent) n += one == what;
    return n;
}

static DWORD WINAPI Run(void* desktop) {
    if (!SetThreadDesktop(static_cast<HDESK>(desktop))) return 1;
    tray::VolumePanel panel;
    if (!panel.Create(GetModuleHandleW(nullptr),
                      [](const char* command) { sent.push_back(command); },
                      [] { return false; })) {
        return 1;
    }
    panel.SetReadout(true, 20, false);
    panel.Relayout(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));

    Drag(panel, true);
    std::printf("  let go at 80, last level sent %d\n", LastLevel());
    Expect(LastLevel() >= 78 && LastLevel() <= 82, "the level let go of is the one sent");
    Expect(Count("volume-settled") == 1, "and the drag is reported over, once");
    Expect(!panel.dragging(), "the drag is over");

    Drag(panel, false);
    std::printf("  mouse taken away at 70, last level sent %d\n", LastLevel());
    Expect(LastLevel() >= 68 && LastLevel() <= 72,
           "the mouse is taken away mid-drag: the level showing is the one sent");
    Expect(Count("volume-settled") == 1, "and that drag is reported over too");
    return 0;
}

int main() {
    HDESK desktop = CreateDesktopW(L"CecPanelTest", nullptr, nullptr, 0,
                                   GENERIC_ALL, nullptr);
    if (!desktop) { std::printf("no desktop to test on\n"); return 1; }
    HANDLE thread = CreateThread(nullptr, 0, Run, desktop, 0, nullptr);
    WaitForSingleObject(thread, 20000);
    DWORD result = 1;
    GetExitCodeThread(thread, &result);
    CloseHandle(thread);
    CloseDesktop(desktop);
    if (result) { std::printf("FAIL  the panel could not be made\n"); return 1; }
    std::printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
    return failures ? 1 : 0;
}
