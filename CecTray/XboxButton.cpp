#include "XboxButton.h"

namespace tray {
namespace {

constexpr WORD kXboxButton = 0x0400;

// The shortest real tap measured was 125ms, so this sees every one twice.
constexpr UINT kLookMs = 50;
// How often to look for a controller that was not there. Asking about an empty
// place is slower than reading a controller, and with none connected this is
// also how often the timer runs at all.
constexpr UINT kSearchMs = 2000;
// Longer than this is a hold. Taps measured up to 282ms.
constexpr DWORD kHoldMs = 1000;
// One tap can be seen twice, by the button bouncing or by a program such as
// Steam that shows Windows a second controller made from the first.
constexpr DWORD kSameTapMs = 700;

}  // namespace

bool XboxButton::Configure(HWND window, UINT_PTR timerId, bool enabled) {
    window_ = window;
    timerId_ = timerId;
    for (Pad& pad : pads_) pad = Pad();
    searched_ = false;
    SetPace(0);
    if (!enabled) return true;

    if (!getState_) {
        // Loaded only once somebody wants it, and then kept.
        if (HMODULE xinput = LoadLibraryExW(L"xinput1_4.dll", nullptr,
                                            LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            getState_ = reinterpret_cast<GetState>(
                GetProcAddress(xinput, MAKEINTRESOURCEA(100)));
        }
        if (!getState_) return false;
    }
    SetPace(kSearchMs);
    return true;
}

void XboxButton::SetPace(UINT ms) {
    if (ms == pace_) return;
    pace_ = ms;
    if (!window_) return;
    if (ms) {
        SetTimer(window_, timerId_, ms, nullptr);
    } else {
        KillTimer(window_, timerId_);
    }
}

bool XboxButton::Tick(DWORD now) {
    if (!getState_ || !pace_) return false;
    // A little early still counts, since a timer set for the same time as this
    // can arrive a moment before it.
    const bool search = !searched_ || now - lastSearch_ >= kSearchMs - 100;
    if (search) {
        searched_ = true;
        lastSearch_ = now;
    }

    bool any = false;
    bool tap = false;
    DWORD held = 0;
    for (DWORD place = 0; place < XUSER_MAX_COUNT; ++place) {
        Pad& pad = pads_[place];
        if (!pad.here && !search) continue;
        XINPUT_STATE state = {};
        if (getState_(place, &state) != ERROR_SUCCESS) {
            // Gone, and with it any press that was under way: a hold that
            // turned the controller off ends like this.
            if (pad.here) Say("gone");
            pad = Pad();
            continue;
        }
        if (!pad.here) Say("connected");
        pad.here = true;
        any = true;
        const bool down = (state.Gamepad.wButtons & kXboxButton) != 0;
        if (down && !pad.down) pad.downSince = now;
        if (!down && pad.down) {
            held = now - pad.downSince;
            if (held < kHoldMs) {
                tap = true;
            } else {
                Say("hold", held);
            }
        }
        pad.down = down;
    }
    SetPace(any ? kLookMs : kSearchMs);

    if (!tap) return false;
    if (tapped_ && now - lastTap_ < kSameTapMs) {
        Say("repeat", held);
        return false;
    }
    Say("tap", held);
    tapped_ = true;
    lastTap_ = now;
    return true;
}

}  // namespace tray
