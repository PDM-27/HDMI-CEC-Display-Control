// A scripted CEC bus behind a scripted adapter.
//
// The adapter is the DPCD register block the real one has, answering through
// AuxBackend, so CecDevice above it is the shipped code. Below it is a bus with
// a television on it and whatever other devices a test wants. Frames take the
// time they take on a real wire (about 24ms a byte), one at a time.
#pragma once

#include "../../CecTest/CecDevice.h"

namespace sim {

using Frame = std::vector<uint8_t>;

enum class Power { On, GoingOff, Off, GoingOn };
const char* PowerName(Power p);

struct TvModel {
    // Each is something a real set did; see HANDOFF.md section 8.
    bool standbyToggles = true;       // TCL: <Standby> while off turns it on
    DWORD offMs = 3000;               // time from <Standby> to off
    DWORD onMs = 3500;                // time from <Image View On> to on
    bool saysOnWhileGoing = true;     // TCL: reports "on" while powering down
    DWORD standbyLockoutMs = 10000;   // TCL: ignores <Standby> after turning on
    bool ignoresWakeWhileGoingOff = true;
    bool answersPower = true;
    bool refusesStandby = false;      // a set that Feature Aborts <Standby>
    bool answersVolume = true;
    bool needsAnnounce = true;        // ignores commands until told an address
    DWORD deafAfterOffMs = 0;         // no acknowledgement this long after off
};

struct Device {
    uint8_t address = 8;
    uint16_t where = 0x2000;
    std::string name = "Device";
    bool isApp = false;               // another PC running this app
    bool awake = true;
    bool acks = true;
};

struct Faults {
    int nackPercent = 0;        // a frame that arrives, reported as refused
    int lostStatusPercent = 0;  // delivered, but its transmit status never comes
    int tornPercent = 0;        // a received frame cut short
    int readFailPercent = 0;    // a DPCD transaction that fails outright
};

struct SentFrame { DWORD at; Frame bytes; bool acked; };

class World {
public:
    std::recursive_mutex mutex;
    TvModel model;
    Faults faults;
    uint32_t seed = 1;

    // ---- the television
    Power power = Power::Off;
    DWORD powerSince = 0;
    DWORD lastOnCommand = 0;
    uint16_t input = 0x1000;
    bool knowsUs = false;
    int volume = 20;
    bool muted = false;
    int keysHeld = 0;            // volume presses without a release
    int standbyWhileOff = 0;     // hard rule 1, counted
    int standbyHeard = 0;

    // ---- the PC's side of the cable
    uint32_t portId = 0x80061082;
    bool cable = true;       // changed through SetCable: an adapter unplugged
    void SetCable(bool in);  // comes back having forgotten its registers
    bool capable = true;
    uint16_t edidAddress = 0x1000;
    bool windowsHasEdid = true;

    std::vector<Device> devices;
    std::vector<SentFrame> sent;       // everything this PC put on the wire
    std::vector<std::string> trace;

    void Note(const char* format, ...);
    void Update();                      // lets transitions finish
    void RemoteTurnsTvOn();
    void RemoteTurnsTvOff();
    void RemoteInput(uint16_t path);    // chosen with the TV's own remote
    void DeviceClaims(size_t index);    // another device takes the screen
    void Queue(const Frame& frame, DWORD delay = 60);
    int CountSent(uint8_t opcode, DWORD since = 0);

    // ---- registers
    bool Read(uint32_t address, uint32_t length, Frame& out);
    bool Write(uint32_t address, const Frame& data);

    bool TvIsOn() { Update(); return power == Power::On || power == Power::GoingOn; }

private:
    struct Incoming { DWORD at; Frame bytes; };
    std::deque<Incoming> incoming_;
    uint8_t control_ = 0;
    uint16_t mask_ = 0x8000;
    uint8_t irq_ = 0;
    uint8_t txInfo_ = 0;
    Frame txBuffer_ = Frame(16);
    uint8_t rxInfo_ = 0;
    Frame rxBuffer_ = Frame(16);
    DWORD txDoneAt_ = 0;
    bool txPending_ = false;
    uint8_t txResult_ = 0;
    DWORD busFreeAt_ = 0;
    bool busUsed_ = false;

    int Percent();
    void Deliver();                     // moves due frames into the registers
    void Transmit();
    bool AckedBy(uint8_t target);
    void Handle(const Frame& frame);
    void TvHandles(const Frame& frame);
    void DeviceHandles(Device& device, const Frame& frame);
    void SetPower(Power p);
};

extern World world;

}  // namespace sim
