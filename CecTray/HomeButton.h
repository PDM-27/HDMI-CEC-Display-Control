// HomeButton.h - notices a tap of a game controller's Home button.
//
// Home is the one with the maker's logo on it, or Nintendo's house. On a console
// it brings the TV to the console. Asked for by somebody with a PC under the TV
// and no keyboard to hand.
//
// A tap counts when it is let go, not when it goes down, because holding the
// same button turns the controller off. Somebody who has moved the TV to
// another input and is putting the controller away does not want it back.
//
// Two ways of looking. What Windows treats as an Xbox controller is asked
// through XInput: the button is not in the documented XInputGetState, but is in
// the one xinput1_4.dll exports as ordinal 100, which has the same shape and is
// what Steam and others use. The rest are read directly, by listening to the
// messages they send anyway. Nothing is ever sent to a controller, since a game
// or Steam may be using it. That is why a Switch controller on a cable is only
// seen while one of them is: it says nothing until a program greets it.
//
// Where the button is in each message comes from SDL's drivers.
//
// It runs on a thread of its own, because opening a Bluetooth controller that
// has just gone can take seconds. The thread does nothing while this is off.
#pragma once

#include <windows.h>
#include <xinput.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace tray {

enum class PadKind { None, Xbox, Ps4, Ps5, Switch, Steam };

// Which controller this is, from its USB IDs and what it says it is for. None
// for anything whose messages this cannot read, and for what XInput covers.
PadKind KindOf(WORD vendor, WORD product, WORD usagePage, WORD usage);

// What one message says about the button. Gone is a wireless receiver saying
// that its controller has left.
enum class HomeState { NotSaid, Up, Down, Gone };
HomeState HomeIn(PadKind kind, size_t longest, const BYTE* message, size_t size);

class HomeButton {
public:
    // Told what a controller did, on this class's own thread: "connected",
    // "gone", "tap", "hold", or "repeat", and how long the button was down
    // where that applies. Only "tap" is for acting on.
    using OnEvent = void (*)(const char* what, PadKind kind, DWORD ms);
    explicit HomeButton(OnEvent onEvent) : onEvent_(onEvent) {}

    void Turn(bool on);
    void Stop();   // before the process ends

    // For the test, which has neither controllers nor a thread.
    using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
    void UseForTest(GetState getState) {
        getState_ = getState;
        testing_ = true;
    }
    void Look(DWORD now);

private:
    struct Press {
        bool here = false;
        bool down = false;
        DWORD since = 0;
    };
    // One controller read directly. Kept where it is for as long as a read is
    // under way, since Windows writes into it.
    struct Reader {
        std::wstring path;
        PadKind kind = PadKind::None;
        HANDLE file = INVALID_HANDLE_VALUE;
        OVERLAPPED overlapped = {};
        std::vector<BYTE> message;
        bool reading = false;
        Press press;
        ~Reader();
    };

    static DWORD WINAPI Thread(LPVOID self);
    void Run();
    void Forget();
    void FindReaders();
    std::unique_ptr<Reader> Open(const std::wstring& path, bool& tryAgain);
    bool Read(Reader& reader, DWORD now);   // false once it is gone
    void Feed(Press& press, PadKind kind, HomeState state, DWORD now);

    OnEvent onEvent_;
    HANDLE thread_ = nullptr;
    HANDLE changed_ = nullptr;
    std::atomic<bool> on_{false};
    std::atomic<bool> stop_{false};

    // The thread's from here on.
    GetState getState_ = nullptr;
    bool testing_ = false;
    Press pads_[XUSER_MAX_COUNT];
    std::vector<std::unique_ptr<Reader>> readers_;
    std::vector<std::wstring> notOurs_;
    bool talking_ = false;   // a reader had something to say this time
    DWORD lastSearch_ = 0;
    bool searched_ = false;
    DWORD lastTap_ = 0;
    bool tapped_ = false;
};

}  // namespace tray
