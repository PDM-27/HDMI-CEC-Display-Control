#include "HomeButton.h"

#include <cfgmgr32.h>
#include <hidsdi.h>

#include <algorithm>

#pragma comment(lib, "cfgmgr32.lib")
#pragma comment(lib, "hid.lib")

namespace tray {
namespace {

constexpr WORD kXboxButton = 0x0400;

// A quick tap lasts about 60ms, so this sees every one of them.
constexpr DWORD kLookMs = 30;
// How often to look for a controller that was not there. Asking XInput about an
// empty place is slower than reading a controller, and with none connected this
// is also how often the thread wakes at all.
constexpr DWORD kSearchMs = 2000;
// Longer than this is a hold. Taps measured up to 313ms.
constexpr DWORD kHoldMs = 1000;
// One tap can be seen twice, by the button bouncing or by a program such as
// Steam that shows Windows a second controller made from the first.
constexpr DWORD kSameTapMs = 700;

constexpr WORD kSony = 0x054C;
constexpr WORD kNintendo = 0x057E;
constexpr WORD kValve = 0x28DE;

// The maker in a device's path, which saves opening every keyboard and mouse on
// the PC to ask. "vid_054c" on a cable and "vid&0002054c" over Bluetooth, where
// the digits in front say who gave out the number.
WORD MakerIn(const std::wstring& path) {
    size_t at = path.find(L"vid_");
    if (at == std::wstring::npos) at = path.find(L"vid&");
    if (at == std::wstring::npos) at = path.find(L"VID_");
    if (at == std::wstring::npos) at = path.find(L"VID&");
    if (at == std::wstring::npos) return 0;
    return static_cast<WORD>(wcstoul(path.c_str() + at + 4, nullptr, 16));
}

std::vector<std::wstring> HidPaths() {
    GUID hid = {};
    HidD_GetHidGuid(&hid);
    std::vector<wchar_t> list;
    CONFIGRET result = CR_BUFFER_SMALL;
    // The list can grow between asking for its size and asking for it.
    for (int attempt = 0; attempt < 3 && result == CR_BUFFER_SMALL; ++attempt) {
        ULONG size = 0;
        if (CM_Get_Device_Interface_List_SizeW(
                &size, &hid, nullptr,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
            return {};
        }
        list.assign(size + 1, L'\0');
        result = CM_Get_Device_Interface_ListW(&hid, nullptr, list.data(), size,
                                               CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    }
    std::vector<std::wstring> paths;
    if (result != CR_SUCCESS) return paths;
    for (const wchar_t* one = list.data(); *one; one += wcslen(one) + 1) {
        const std::wstring path = one;
        const WORD maker = MakerIn(path);
        if (maker == kSony || maker == kNintendo || maker == kValve) {
            paths.push_back(path);
        }
    }
    return paths;
}

bool Has(const std::vector<std::wstring>& list, const std::wstring& one) {
    return std::find(list.begin(), list.end(), one) != list.end();
}

}  // namespace

PadKind KindOf(WORD vendor, WORD product, WORD usagePage, WORD usage) {
    const bool pad = usagePage == 1 && (usage == 4 || usage == 5);
    if (vendor == kSony && pad) {
        switch (product) {
            case 0x05C4: case 0x09CC:   // the two DualShock 4s
            case 0x0BA0:                // and their USB receiver
                return PadKind::Ps4;
            case 0x0CE6: case 0x0DF2:   // DualSense, DualSense Edge
                return PadKind::Ps5;
        }
    }
    // The Pro Controller, which many other makers' controllers claim to be, and
    // the right Joy-Con. The left one has no Home button.
    if (vendor == kNintendo && pad && (product == 0x2009 || product == 0x2007)) {
        return PadKind::Switch;
    }
    // The 2026 Steam Controller: cable, Bluetooth, and its two receivers. Its
    // own messages come beside the mouse and keyboard it pretends to be.
    if (vendor == kValve && product >= 0x1302 && product <= 0x1305 &&
        usagePage == 0xFF00 && usage == 1) {
        return PadKind::Steam;
    }
    return PadKind::None;
}

HomeState HomeIn(PadKind kind, size_t longest, const BYTE* message, size_t size) {
    if (!size) return HomeState::NotSaid;
    size_t at = 0;
    BYTE bit = 0x01;
    const BYTE number = message[0];
    switch (kind) {
        case PadKind::Ps4:
            if (number == 0x01) {
                at = 7;
            } else if (number >= 0x11 && number <= 0x19 && size > 1 &&
                       (message[1] & 0x80)) {
                // Over Bluetooth once a game has asked for more. The bit says
                // that this one is about the buttons and not only sound.
                at = 9;
            }
            break;
        case PadKind::Ps5:
            if (number == 0x01) {
                // The same number means two things. Over Bluetooth it is the
                // short message a DualShock 4 sends, and the length Windows
                // gives for the controller tells which it is on.
                at = longest == 64 ? 10 : 7;
            } else if (number == 0x31) {
                at = 11;
            }
            break;
        case PadKind::Switch:
            bit = 0x10;
            if (number == 0x3F) {
                at = 2;
            } else if (number == 0x21 || number == 0x30 || number == 0x31) {
                at = 4;
            }
            break;
        case PadKind::Steam:
            if (number == 0x42 || number == 0x45 || number == 0x47) {
                at = 4;
            } else if ((number == 0x46 || number == 0x79) && size > 1 &&
                       message[1] == 1) {
                return HomeState::Gone;
            }
            break;
        default:
            break;
    }
    if (!at || at >= size) return HomeState::NotSaid;
    return (message[at] & bit) ? HomeState::Down : HomeState::Up;
}

HomeButton::Reader::~Reader() {
    if (file != INVALID_HANDLE_VALUE) {
        if (reading) {
            // Waited for, because until it has let go Windows may still write
            // into the memory this is about to give back.
            DWORD size = 0;
            CancelIoEx(file, &overlapped);
            GetOverlappedResult(file, &overlapped, &size, TRUE);
        }
        CloseHandle(file);
    }
    if (overlapped.hEvent) CloseHandle(overlapped.hEvent);
}

void HomeButton::Turn(bool on) {
    if (on_.exchange(on) == on) return;
    if (!thread_) {
        if (!on) return;
        changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!changed_) return;
        thread_ = CreateThread(nullptr, 0, Thread, this, 0, nullptr);
        return;
    }
    SetEvent(changed_);
}

void HomeButton::Stop() {
    if (!thread_) return;
    stop_ = true;
    SetEvent(changed_);
    WaitForSingleObject(thread_, 3000);
}

DWORD WINAPI HomeButton::Thread(LPVOID self) {
    static_cast<HomeButton*>(self)->Run();
    return 0;
}

void HomeButton::Run() {
    // Loaded only once somebody wants it, and then kept.
    if (HMODULE xinput = LoadLibraryExW(L"xinput1_4.dll", nullptr,
                                        LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        getState_ = reinterpret_cast<GetState>(
            GetProcAddress(xinput, MAKEINTRESOURCEA(100)));
    }
    while (!stop_) {
        if (!on_) {
            Forget();
            WaitForSingleObject(changed_, INFINITE);
            continue;
        }
        Look(GetTickCount());

        // A controller that talks all the time is looked in on, not listened
        // to: some send a thousand messages a second, and two of them are
        // enough. One that only speaks up when something changes wakes this.
        bool xbox = false;
        for (const Press& pad : pads_) xbox = xbox || pad.here;
        const DWORD wait = xbox || talking_ ? kLookMs : kSearchMs;
        HANDLE waits[MAXIMUM_WAIT_OBJECTS] = {changed_};
        DWORD count = 1;
        if (!talking_) {
            for (const auto& reader : readers_) {
                if (reader->reading && count < MAXIMUM_WAIT_OBJECTS) {
                    waits[count++] = reader->overlapped.hEvent;
                }
            }
        }
        WaitForMultipleObjects(count, waits, FALSE, wait);
    }
    Forget();
}

void HomeButton::Forget() {
    for (Press& pad : pads_) pad = Press();
    readers_.clear();
    notOurs_.clear();
    searched_ = false;
    talking_ = false;
}

void HomeButton::Look(DWORD now) {
    const bool search = !searched_ || now - lastSearch_ >= kSearchMs;
    if (search) {
        searched_ = true;
        lastSearch_ = now;
        if (!testing_) FindReaders();
    }

    for (DWORD place = 0; getState_ && place < XUSER_MAX_COUNT; ++place) {
        Press& pad = pads_[place];
        if (!pad.here && !search) continue;
        XINPUT_STATE state = {};
        if (getState_(place, &state) != ERROR_SUCCESS) {
            Feed(pad, PadKind::Xbox, HomeState::Gone, now);
        } else {
            Feed(pad, PadKind::Xbox,
                 (state.Gamepad.wButtons & kXboxButton) ? HomeState::Down
                                                        : HomeState::Up,
                 now);
        }
    }

    talking_ = false;
    for (size_t i = 0; i < readers_.size();) {
        if (Read(*readers_[i], now)) {
            ++i;
        } else {
            Feed(readers_[i]->press, readers_[i]->kind, HomeState::Gone, now);
            readers_.erase(readers_.begin() + i);
        }
    }
}

void HomeButton::FindReaders() {
    const std::vector<std::wstring> paths = HidPaths();
    notOurs_.erase(std::remove_if(notOurs_.begin(), notOurs_.end(),
                                  [&](const std::wstring& path) {
                                      return !Has(paths, path);
                                  }),
                   notOurs_.end());
    for (const std::wstring& path : paths) {
        if (Has(notOurs_, path)) continue;
        bool open = false;
        for (const auto& reader : readers_) open = open || reader->path == path;
        if (open) continue;
        bool tryAgain = false;
        if (std::unique_ptr<Reader> reader = Open(path, tryAgain)) {
            readers_.push_back(std::move(reader));
        } else if (!tryAgain) {
            notOurs_.push_back(path);
        }
    }
}

std::unique_ptr<HomeButton::Reader> HomeButton::Open(const std::wstring& path,
                                                     bool& tryAgain) {
    auto reader = std::make_unique<Reader>();
    reader->path = path;
    // Reading only, and sharing everything, so that this is not in the way of a
    // game or Steam. The one thing it does stop is a program asking to have the
    // controller all to itself, which Windows refuses while anybody listens.
    reader->file = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (reader->file == INVALID_HANDLE_VALUE) {
        // Windows keeps keyboards and mice to itself, and that will not change.
        // Anything else may only be busy.
        tryAgain = GetLastError() != ERROR_ACCESS_DENIED;
        return nullptr;
    }
    HIDD_ATTRIBUTES ids = {sizeof(ids)};
    PHIDP_PREPARSED_DATA described = nullptr;
    if (!HidD_GetAttributes(reader->file, &ids) ||
        !HidD_GetPreparsedData(reader->file, &described)) {
        tryAgain = true;
        return nullptr;
    }
    HIDP_CAPS caps = {};
    HidP_GetCaps(described, &caps);
    HidD_FreePreparsedData(described);
    reader->kind = KindOf(ids.VendorID, ids.ProductID, caps.UsagePage, caps.Usage);
    if (reader->kind == PadKind::None || !caps.InputReportByteLength) return nullptr;

    reader->message.resize(caps.InputReportByteLength);
    reader->overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!reader->overlapped.hEvent) {
        tryAgain = true;
        return nullptr;
    }
    // Windows keeps the latest few messages and drops the older ones. The
    // fewest it allows is plenty, since only the newest matters.
    HidD_SetNumInputBuffers(reader->file, 2);
    return reader;
}

bool HomeButton::Read(Reader& reader, DWORD now) {
    // No more than Windows can have kept, with a little to spare, so that one
    // very talkative controller cannot hold this here.
    for (int i = 0; i < 8; ++i) {
        DWORD size = 0;
        if (!reader.reading) {
            const HANDLE event = reader.overlapped.hEvent;
            reader.overlapped = {};
            reader.overlapped.hEvent = event;
            if (!ReadFile(reader.file, reader.message.data(),
                          static_cast<DWORD>(reader.message.size()), nullptr,
                          &reader.overlapped) &&
                GetLastError() != ERROR_IO_PENDING) {
                return false;
            }
            reader.reading = true;
        }
        if (!GetOverlappedResult(reader.file, &reader.overlapped, &size, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return true;
            reader.reading = false;
            return false;
        }
        reader.reading = false;
        talking_ = true;
        Feed(reader.press, reader.kind,
             HomeIn(reader.kind, reader.message.size(), reader.message.data(), size),
             now);
    }
    return true;
}

void HomeButton::Feed(Press& press, PadKind kind, HomeState state, DWORD now) {
    if (state == HomeState::NotSaid) return;
    if (state == HomeState::Gone) {
        // And with it any press that was under way: a hold that turned the
        // controller off ends like this.
        if (press.here) onEvent_("gone", kind, 0);
        press = Press();
        return;
    }
    if (!press.here) onEvent_("connected", kind, 0);
    press.here = true;

    const bool down = state == HomeState::Down;
    if (down == press.down) return;
    press.down = down;
    if (down) {
        press.since = now;
        return;
    }
    const DWORD held = now - press.since;
    if (held >= kHoldMs) {
        onEvent_("hold", kind, held);
    } else if (tapped_ && now - lastTap_ < kSameTapMs) {
        onEvent_("repeat", kind, held);
    } else {
        tapped_ = true;
        lastTap_ = now;
        onEvent_("tap", kind, held);
    }
}

}  // namespace tray
