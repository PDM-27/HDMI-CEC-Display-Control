#define SIM_WORLD
#include "sim_shim.h"

#include <cstdarg>

#include "sim_world.h"

#pragma comment(lib, "winmm.lib")

namespace sim {

World world;

const char* PowerName(Power p) {
    switch (p) {
        case Power::On: return "ON";
        case Power::GoingOff: return "going off";
        case Power::Off: return "OFF";
        default: return "going on";
    }
}

void World::Note(const char* format, ...) {
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    char line[300];
    snprintf(line, sizeof(line), "%10lu  %s", SimTick(), text);
    std::lock_guard<std::recursive_mutex> guard(mutex);
    trace.push_back(line);
}

int World::Percent() {
    seed = seed * 1103515245u + 12345u;
    return static_cast<int>((seed >> 16) % 100);
}

void World::SetPower(Power p) {
    if (power == p) return;
    power = p;
    powerSince = SimTick();
    Note("TV %s", PowerName(p));
    // A set that has been off has to be told who is there again.
    if (p == Power::Off) knowsUs = false;
}

void World::SetCable(bool in) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    cable = in;
    if (in) return;
    control_ = 0;
    mask_ = 0x8000;
    irq_ = txInfo_ = rxInfo_ = 0;
    txPending_ = false;
    incoming_.clear();
}

void World::Update() {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    const DWORD since = SimTick() - powerSince;
    if (power == Power::GoingOff && since >= model.offMs) SetPower(Power::Off);
    if (power == Power::GoingOn && since >= model.onMs) SetPower(Power::On);
}

void World::RemoteTurnsTvOn() {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    Update();
    Note("remote: TV on");
    if (power != Power::On) SetPower(Power::GoingOn);
}

void World::RemoteTurnsTvOff() {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    Update();
    Note("remote: TV off");
    if (power != Power::Off) SetPower(Power::GoingOff);
    Queue({0x0F, 0x36});
}

void World::RemoteInput(uint16_t path) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    const uint16_t from = input;
    input = path;
    Note("remote: input %04X", path);
    Queue({0x0F, 0x80, static_cast<uint8_t>(from >> 8), static_cast<uint8_t>(from),
           static_cast<uint8_t>(path >> 8), static_cast<uint8_t>(path)});
    Queue({0x0F, 0x86, static_cast<uint8_t>(path >> 8), static_cast<uint8_t>(path)});
}

void World::DeviceClaims(size_t index) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    const Device& d = devices[index];
    Update();
    if (power == Power::Off) SetPower(Power::GoingOn);
    input = d.where;
    Note("%s takes the screen", d.name.c_str());
    Queue({static_cast<uint8_t>((d.address << 4) | 0xF), 0x82,
           static_cast<uint8_t>(d.where >> 8), static_cast<uint8_t>(d.where)});
}

void World::Queue(const Frame& frame, DWORD delay) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    Frame out = frame;
    if (out.size() > 2 && Percent() < faults.tornPercent) {
        out.resize(1 + Percent() % (out.size() - 1));
    }
    const DWORD now = SimTick();
    DWORD start = now + delay;
    if (busUsed_ && static_cast<LONG>(busFreeAt_ - start) > 0) start = busFreeAt_;
    busUsed_ = true;
    busFreeAt_ = start + 5 + 24 * static_cast<DWORD>(out.size());
    incoming_.push_back({busFreeAt_, out});
}

int World::CountSent(uint8_t opcode, DWORD since) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    int n = 0;
    for (const SentFrame& s : sent) {
        if (s.bytes.size() >= 2 && s.bytes[1] == opcode &&
            (!since || static_cast<LONG>(s.at - since) >= 0)) {
            ++n;
        }
    }
    return n;
}

void World::Deliver() {
    const DWORD now = SimTick();
    if (txPending_ && static_cast<LONG>(now - txDoneAt_) >= 0) {
        txPending_ = false;
        if (txResult_) {
            irq_ |= txResult_;
            txInfo_ &= 0x7F;
        }
    }
    while (!incoming_.empty() && static_cast<LONG>(now - incoming_.front().at) >= 0) {
        const Frame frame = incoming_.front().bytes;
        incoming_.pop_front();
        const uint8_t to = frame[0] & 0x0F;
        if (!(control_ & 1) || !(mask_ & (1u << to))) continue;   // not ours to hear
        if (irq_ & cec::kIrqRxMessageInfoValid) {
            irq_ |= cec::kIrqRxMessageOverflow;   // one buffer, and it was full
            continue;
        }
        std::fill(rxBuffer_.begin(), rxBuffer_.end(), static_cast<uint8_t>(0));
        std::copy(frame.begin(), frame.end(), rxBuffer_.begin());
        rxInfo_ = static_cast<uint8_t>(frame.size() - 1);
        irq_ |= cec::kIrqRxMessageInfoValid;
    }
}

bool World::Read(uint32_t address, uint32_t length, Frame& out) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    out.clear();
    if (!cable || Percent() < faults.readFailPercent) return false;
    Update();
    Deliver();
    for (uint32_t i = 0; i < length; ++i) {
        const uint32_t at = address + i;
        uint8_t value = 0;
        if (at == cec::kCecTunnelingCapability) value = capable ? 1 : 0;
        else if (at == cec::kCecTunnelingControl) value = control_;
        else if (at == cec::kCecRxMessageInfo) value = rxInfo_;
        else if (at == cec::kCecTxMessageInfo) value = txInfo_;
        else if (at == cec::kCecTunnelingIrqFlags) value = irq_;
        else if (at == cec::kCecLogicalAddressMask) value = mask_ & 0xFF;
        else if (at == cec::kCecLogicalAddressMask + 1) value = mask_ >> 8;
        else if (at >= cec::kCecRxMessageBuffer && at < cec::kCecRxMessageBuffer + 16)
            value = rxBuffer_[at - cec::kCecRxMessageBuffer];
        out.push_back(value);
    }
    return true;
}

bool World::Write(uint32_t address, const Frame& data) {
    std::lock_guard<std::recursive_mutex> guard(mutex);
    if (!cable || Percent() < faults.readFailPercent) return false;
    Update();
    Deliver();
    for (uint32_t i = 0; i < data.size(); ++i) {
        const uint32_t at = address + i;
        if (at == cec::kCecTunnelingControl) control_ = data[i];
        else if (at == cec::kCecTunnelingIrqFlags) irq_ &= ~data[i];   // write one to clear
        else if (at == cec::kCecLogicalAddressMask) mask_ = (mask_ & 0xFF00) | data[i];
        else if (at == cec::kCecLogicalAddressMask + 1)
            mask_ = static_cast<uint16_t>((mask_ & 0xFF) | (data[i] << 8));
        else if (at >= cec::kCecTxMessageBuffer && at < cec::kCecTxMessageBuffer + 16)
            txBuffer_[at - cec::kCecTxMessageBuffer] = data[i];
        else if (at == cec::kCecTxMessageInfo) {
            txInfo_ = data[i];
            if (data[i] & 0x80) Transmit();
        }
    }
    return true;
}

bool World::AckedBy(uint8_t target) {
    if (target == 15) return true;
    if (target == 0) {
        return !(model.deafAfterOffMs && power == Power::Off &&
                 SimTick() - powerSince < model.deafAfterOffMs);
    }
    for (const Device& d : devices) {
        if (d.address == target && d.acks) return true;
    }
    return false;
}

void World::Transmit() {
    const Frame frame(txBuffer_.begin(), txBuffer_.begin() + (txInfo_ & 0x0F) + 1);
    const DWORD now = SimTick();
    DWORD start = now;
    if (busUsed_ && static_cast<LONG>(busFreeAt_ - start) > 0) start = busFreeAt_;
    busUsed_ = true;
    busFreeAt_ = start + 5 + 24 * static_cast<DWORD>(frame.size());
    txDoneAt_ = busFreeAt_;
    txPending_ = true;
    const bool acked =
        AckedBy(frame[0] & 0x0F) && Percent() >= faults.nackPercent;
    txResult_ = Percent() < faults.lostStatusPercent
                    ? static_cast<uint8_t>(0)
                    : acked ? cec::kIrqTxMessageSent : cec::kIrqTxAddressNackError;
    sent.push_back({now, frame, acked});
    if (acked) Handle(frame);
}

void World::Handle(const Frame& frame) {
    if (frame.size() < 2) return;
    const uint8_t to = frame[0] & 0x0F;
    if (to == 0 || to == 15) TvHandles(frame);
    for (Device& d : devices) {
        if (d.acks && (to == d.address || to == 15)) DeviceHandles(d, frame);
    }
}

void World::TvHandles(const Frame& f) {
    const uint8_t us = f[0] >> 4;
    const bool direct = (f[0] & 0x0F) == 0;
    const uint8_t back = us;   // TV (0) to us
    const DWORD now = SimTick();
    switch (f[1]) {
        case 0x84:
            if (power != Power::Off) knowsUs = true;
            else knowsUs = true;
            break;
        case 0x04:
        case 0x0D:
            lastOnCommand = now;
            if (power == Power::Off) SetPower(Power::GoingOn);
            else if (power == Power::GoingOff && !model.ignoresWakeWhileGoingOff)
                SetPower(Power::GoingOn);
            break;
        case 0x82:
            if (f.size() == 4 && (power == Power::On || power == Power::GoingOn)) {
                input = static_cast<uint16_t>((f[2] << 8) | f[3]);
            }
            break;
        case 0x86: {
            if (f.size() != 4) break;
            const uint16_t path = static_cast<uint16_t>((f[2] << 8) | f[3]);
            if (power == Power::On) input = path;
            break;
        }
        case 0x36:
            ++standbyHeard;
            if (model.refusesStandby) {
                Queue({back, 0x00, 0x36, 0x00});
                break;
            }
            if (model.needsAnnounce && !knowsUs) {
                Note("TV ignored <Standby>: it does not know this device");
                break;
            }
            if (power == Power::Off || power == Power::GoingOff) {
                ++standbyWhileOff;
                Note("<Standby> while %s", PowerName(power));
                if (model.standbyToggles) SetPower(Power::GoingOn);
                break;
            }
            if (lastOnCommand && now - lastOnCommand < model.standbyLockoutMs &&
                now - powerSince < model.standbyLockoutMs) {
                Note("TV ignored <Standby>: still in its lockout");
                break;
            }
            SetPower(Power::GoingOff);
            break;
        case 0x8F: {
            if (!model.answersPower) break;
            uint8_t say = 0x01;
            if (power == Power::On) say = 0x00;
            if (power == Power::GoingOn) say = 0x02;
            if (power == Power::GoingOff) say = model.saysOnWhileGoing ? 0x00 : 0x03;
            Queue({back, 0x90, say}, 80);
            break;
        }
        case 0x46: Queue({back, 0x47, 'T', 'V'}); break;
        case 0x83: Queue({0x0F, 0x84, 0x00, 0x00, 0x00}); break;
        case 0x8C: Queue({0x0F, 0x87, 0x00, 0x80, 0x45}); break;
        case 0x9F: Queue({back, 0x9E, 0x05}); break;
        case 0x44:
            if (f.size() < 3) break;
            if (f[2] == 0x6C) { if (power == Power::On) SetPower(Power::GoingOff); break; }
            if (power != Power::On) break;
            if (f[2] == 0x41) { volume = (std::min)(100, volume + 1); keysHeld = 1; }
            if (f[2] == 0x42) { volume = (std::max)(0, volume - 1); keysHeld = 1; }
            if (f[2] == 0x43) { muted = !muted; keysHeld = 1; }
            break;
        case 0x45: keysHeld = 0; break;
        case 0x71:
            if (!model.answersVolume) Queue({back, 0x00, 0x71, 0x00});
            else Queue({back, 0x7A, static_cast<uint8_t>((muted ? 0x80 : 0) | volume)});
            break;
        case 0x73:
            if (f.size() == 3) volume = f[2] & 0x7F;
            break;
        case 0xA0:
            if (direct) Queue({back, 0x00, 0xA0, 0x00});
            break;
        default: break;
    }
}

void World::DeviceHandles(Device& d, const Frame& f) {
    const uint8_t us = f[0] >> 4;
    const bool direct = (f[0] & 0x0F) != 15;
    const uint8_t back = static_cast<uint8_t>((d.address << 4) | us);
    const uint8_t all = static_cast<uint8_t>((d.address << 4) | 15);
    const uint8_t hi = static_cast<uint8_t>(d.where >> 8), lo = static_cast<uint8_t>(d.where);
    auto app = [&](uint8_t to, uint8_t verb) {
        Frame out = {to, 0xA0, 'C', 'E', 'C', 1, verb, hi, lo};
        for (size_t i = 0; i < d.name.size() && out.size() < 16; ++i) out.push_back(d.name[i]);
        Queue(out);
    };
    if (f[1] == 0x85 && input == d.where && d.awake) {
        Queue({all, 0x82, hi, lo});
    }
    if (f[1] == 0x86 && f.size() == 4 && f[2] == hi && f[3] == lo && d.awake) {
        input = d.where;
        Queue({all, 0x82, hi, lo});
    }
    if (f[1] == 0xA0 && f.size() >= 7 && f[2] == 'C') {
        if (!d.isApp) { if (direct) Queue({back, 0x00, 0xA0, 0x00}); return; }
        if (f[6] == 1) app(back, 2);
        if (f[6] == 3 && direct) {
            Queue({back, 0xA0, 'C', 'E', 'C', 1, 4});
            input = d.where;
            Queue({all, 0x82, hi, lo});
        }
        return;
    }
    if (!direct) return;
    switch (f[1]) {
        case 0x46: { Frame out = {back, 0x47}; out.insert(out.end(), d.name.begin(), d.name.end());
                     Queue(out); break; }
        case 0x83: Queue({all, 0x84, hi, lo, static_cast<uint8_t>(d.address == 5 ? 5 : 4)}); break;
        case 0x8C: Queue({all, 0x87, 0x00, 0x10, 0xFA}); break;
        case 0x8F: Queue({back, 0x90, static_cast<uint8_t>(d.awake ? 0 : 1)}); break;
        case 0x71: if (d.address == 5) Queue({back, 0x7A, static_cast<uint8_t>(volume)});
                   else Queue({back, 0x00, 0x71, 0x00}); break;
        default: break;
    }
}

// ------------------------------------------------------------------ adapter

class SimBackend final : public cec::AuxBackend {
public:
    const char* Name() const override { return "sim"; }
    bool Open() override { return true; }
    bool EnumeratePorts(std::vector<cec::AuxPort>& out) override {
        std::lock_guard<std::recursive_mutex> guard(world.mutex);
        out.clear();
        if (!world.cable) { error_ = "no GPU backend reported a CEC-capable port"; return false; }
        cec::AuxPort port;
        port.backend = "sim";
        port.adapterName = "Simulated GPU";
        port.portId = world.portId;
        out.push_back(port);
        return true;
    }
    bool ReadDpcd(const cec::AuxPort& port, uint32_t address, uint32_t length,
                  Frame& out) override {
        if (!Live(port) || !world.Read(address, length, out)) return Fail();
        return true;
    }
    bool WriteDpcd(const cec::AuxPort& port, uint32_t address, const Frame& data) override {
        if (!Live(port) || !world.Write(address, data)) return Fail();
        return true;
    }
    bool ReadI2c(const cec::AuxPort& port, uint8_t, uint32_t length, Frame& out) override {
        if (!Live(port)) return Fail();
        const Frame edid = Edid();
        if (offset_ + length > edid.size()) return Fail();
        out.assign(edid.begin() + offset_, edid.begin() + offset_ + length);
        return true;
    }
    bool WriteI2c(const cec::AuxPort& port, uint8_t, const Frame& data) override {
        if (!Live(port)) return Fail();
        offset_ = data.empty() ? 0 : data[0];
        return true;
    }
    const std::string& LastError() const override { return error_; }

    static Frame Edid() {
        Frame e(256, 0);
        const uint8_t head[] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x50, 0x6C,
                                0x53, 0x96, 1, 0, 1, 0};
        std::copy(std::begin(head), std::end(head), e.begin());
        const char name[] = "Beyond TV\n   ";
        e[57] = 0xFC;
        std::copy(name, name + 13, e.begin() + 59);
        e[126] = 1;
        e[128] = 0x02; e[129] = 3; e[130] = 4 + 6;
        e[132] = (3 << 5) | 5; e[133] = 0x03; e[134] = 0x0C; e[135] = 0x00;
        e[136] = static_cast<uint8_t>(world.edidAddress >> 8);
        e[137] = static_cast<uint8_t>(world.edidAddress);
        uint8_t sum = 0;
        for (int i = 0; i < 127; ++i) sum = static_cast<uint8_t>(sum + e[i]);
        e[127] = static_cast<uint8_t>(0 - sum);
        return e;
    }

private:
    bool Live(const cec::AuxPort& port) const { return world.cable && port.portId == world.portId; }
    bool Fail() { SimSleep(100); error_ = "DpAuxChannelControl failed: NVAPI_INVALID_ARGUMENT"; return false; }
    std::string error_;
    size_t offset_ = 0;
};

}  // namespace sim

namespace cec {
std::vector<std::unique_ptr<AuxBackend>> CreateAllBackends() {
    std::vector<std::unique_ptr<AuxBackend>> all;
    all.push_back(std::make_unique<sim::SimBackend>());
    return all;
}
bool ReadEdidFromWindows(std::vector<uint8_t>& out, std::string* error) {
    if (!sim::world.windowsHasEdid) { if (error) *error = "none"; return false; }
    out = sim::SimBackend::Edid();
    return true;
}
}  // namespace cec

// --------------------------------------------------------------- this Windows

static DWORD g_tickBase = 1000000;
void SimSetTickBase(DWORD base) { g_tickBase = base; }

static double Seconds() {
    static LARGE_INTEGER frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    static LARGE_INTEGER origin = [] { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - origin.QuadPart) / frequency.QuadPart;
}
DWORD SimTick() {
    return g_tickBase + static_cast<DWORD>(static_cast<unsigned long long>(Seconds() * 1000.0 * kSimSpeed));
}
void SimSleep(DWORD ms) {
    thread_local HANDLE timer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(ms) * 10000 / kSimSpeed;
    if (!due.QuadPart || !timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        ::SwitchToThread();
        return;
    }
    ::WaitForSingleObject(timer, INFINITE);
}
static DWORD Real(DWORD ms) { return ms == INFINITE ? INFINITE : (ms + kSimSpeed - 1) / kSimSpeed; }
DWORD SimWaitOne(HANDLE h, DWORD ms) { return ::WaitForSingleObject(h, Real(ms)); }
DWORD SimWaitMany(DWORD n, const HANDLE* h, BOOL all, DWORD ms) {
    return ::WaitForMultipleObjects(n, h, all, Real(ms));
}
HKEY SimHive() {
    static HKEY hive = [] {
        HKEY key = nullptr;
        const std::wstring path = L"Software\\CecServiceSim\\" + std::to_wstring(GetCurrentProcessId());
        const LONG made = RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_ALL_ACCESS, nullptr, &key, nullptr);
        if (made != ERROR_SUCCESS) printf("  FAIL  registry error %ld\n", made);
        return key;
    }();
    return hive;
}
void SimDropHive() {
    RegCloseKey(SimHive());
    RegDeleteTreeW(HKEY_CURRENT_USER,
                   (L"Software\\CecServiceSim\\" + std::to_wstring(GetCurrentProcessId())).c_str());
}
HANDLE SimCreateEvent(LPSECURITY_ATTRIBUTES, BOOL manual, BOOL set, LPCWSTR) {
    return ::CreateEventW(nullptr, manual, set, nullptr);
}
std::wstring SimPipeName(LPCWSTR name) {
    return std::wstring(name) + L"-sim" + std::to_wstring(GetCurrentProcessId());
}
HANDLE SimCreatePipe(LPCWSTR name, DWORD open, DWORD mode, DWORD instances, DWORD out,
                     DWORD in, DWORD timeout, LPSECURITY_ATTRIBUTES security) {
    return ::CreateNamedPipeW(SimPipeName(name).c_str(), open, mode, instances, out, in,
                              timeout, security);
}
HANDLE SimOpenFile(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES security,
                   DWORD how, DWORD flags, HANDLE templateFile) {
    // The installed service's own pipe is never opened from here.
    const std::wstring path = wcsncmp(name, L"\\\\.\\pipe\\", 9) == 0 ? SimPipeName(name) : name;
    return ::CreateFileW(path.c_str(), access, share, security, how, flags, templateFile);
}
LPHANDLER_FUNCTION_EX g_simHandler = nullptr;
std::atomic<DWORD> g_simState{0};
std::atomic<DWORD> g_simScreen{1};
SERVICE_STATUS_HANDLE SimRegisterHandler(LPCWSTR, LPHANDLER_FUNCTION_EX fn, LPVOID) {
    g_simHandler = fn;
    return reinterpret_cast<SERVICE_STATUS_HANDLE>(1);
}
BOOL SimSetStatus(SERVICE_STATUS_HANDLE, LPSERVICE_STATUS status) {
    g_simState = status->dwCurrentState;
    return TRUE;
}
HPOWERNOTIFY SimRegisterPower(HANDLE, LPCGUID, DWORD) { return reinterpret_cast<HPOWERNOTIFY>(1); }
bool g_simModernStandby = false;
LONG SimPowerInformation(POWER_INFORMATION_LEVEL, PVOID, ULONG, PVOID out, ULONG size) {
    memset(out, 0, size);
    static_cast<SYSTEM_POWER_CAPABILITIES*>(out)->AoAc = g_simModernStandby;
    return 0;
}
