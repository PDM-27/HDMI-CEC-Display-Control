// XboxButton.h - notices a tap of the Xbox button on a controller.
//
// On a console that button brings the TV to it. Asked for by somebody with a PC
// under the TV and no keyboard to hand.
//
// The button is not in the documented XInputGetState. It is in the one that
// xinput1_4.dll exports as ordinal 100, which has the same shape and is what
// Steam and others use. If a Windows ever drops it, Configure says so.
//
// A tap counts when it is let go, not when it goes down, because holding the
// same button turns the controller off. Somebody who has moved the TV to
// another input and is putting the controller away does not want it back.
//
// It looks rather than being told: there is nothing to be told by. Measured with
// a wired controller, looking does not count as input, so the screen and the PC
// still go to sleep, and it sees the button from behind a full screen game and
// Xbox mode.
//
// UI thread only.
#pragma once

#include <windows.h>
#include <xinput.h>

namespace tray {

class XboxButton {
public:
    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

    // Told what the controller did, for the log: "connected", "gone", "tap",
    // "hold", or "repeat", and how long the button was down where that applies.
    using Note = void (*)(const char* what, DWORD ms);
    void TellMe(Note note) { note_ = note; }

    // Starts or stops looking. The timer is on the given window, which passes
    // it to Tick. False if this Windows has no way to read the button.
    bool Configure(HWND window, UINT_PTR timerId, bool enabled);

    // The timer. True when the button has just been tapped.
    bool Tick(DWORD now);

    // For the test, which has no controller.
    void UseForTest(GetState getState) { getState_ = getState; }

private:
    struct Pad {
        bool here = false;
        bool down = false;
        DWORD downSince = 0;
    };

    void SetPace(UINT ms);
    void Say(const char* what, DWORD ms = 0) const {
        if (note_) note_(what, ms);
    }

    GetState getState_ = nullptr;
    Note note_ = nullptr;
    HWND window_ = nullptr;
    UINT_PTR timerId_ = 0;
    UINT pace_ = 0;
    Pad pads_[XUSER_MAX_COUNT];
    DWORD lastSearch_ = 0;
    bool searched_ = false;
    DWORD lastTap_ = 0;
    bool tapped_ = false;
};

}  // namespace tray
