# Logic tests

Small programs that check one decision each, and a simulator that runs the whole
service against a television made of code. They exist because every one of them
caught a bug that reading the code had not, including bugs in the fix being
written at the time.

Five of them (alloc, addressmove, port, devices, and recovery) are **copies, not
links**. Each restates the function it tests, so changing the service does not
change the test, and the two drifting apart is itself the signal to look. Where
a test disagrees with the service, read both before deciding which is wrong. The
rest use the real sources.

## Running them

`run-tests.cmd` builds and runs all but the simulator, finding Visual Studio itself, and
exits non-zero if any check fails. Each test prints one line per check.

To build one by hand, from a Visual Studio developer prompt:

```
cl /nologo /EHsc /std:c++17 /W4 alloc_test.cpp /Fe:alloc_test.exe && alloc_test.exe
```

`pipe_test.cpp` is the exception: it links the real `PipeServer.cpp` and so
needs its include path, and it opens two named pipes under test names, so it
must not run while something else holds them:

```
cl /nologo /EHsc /std:c++17 /W3 pipe_test.cpp ..\CecService\PipeServer.cpp ^
   /I ..\CecService /Fe:pipe_test.exe && pipe_test.exe
```

## What each one covers

- **alloc_test** - the candidate selection inside `AllocateLogicalAddress`: the
  avoid mask, the two-poll confirmation, the mask being a preference rather than
  a cage, and the difference between a full bus and one that could not be
  probed. Caught a real flaw in the anti-deadlock guard: counting this device's
  own address as usable made the fallback dead code. Also the address a
  rebuilt device starts on (`set_logicalAddress` and the order `AcquireDevice`
  seeds it in), which is the address a wake keeps, and why the seed matters to
  the mask: unseeded, the own-address exemption fell on 4 whoever held it.
- **addressmove_test** - every path through `MoveIfAddressTaken`: keeping an
  address that turned out free, a genuine move, a move onto Free Use, the
  retry leash and its limit, and the dangerous case where an address is chosen
  but the mask cannot be restored, which must never be reported as a move.
- **port_test** - `ClaimPort` and the `ListDevices` deduplication, against the
  field cases: a soundbar moved onto the port an Apple TV held, the swap
  completing, a bare announcement failing to take a port from a PC whose claim
  carried this app's vendor ID, and the address mask built by
  `TidyPeerAddresses` including a sleeping PC. Also `NotePeer`'s rule that a
  new address is asked directly before it counts as a PC running this app,
  against the torn frames of 2026-10-06 that made a Chromecast into "DESK";
  the minute of silence after which a "PC" that answers polls without a hello
  is taken for an ordinary device, against the Apple TV taking a sleeping
  PC's address on the Vizio; and a device on a new input being asked its name
  again.
- **devices_test** - the `DEVICES` line end to end, the service's exact reply
  builder fed to the tray's exact parser. The field positions there have broken
  twice; this is the cheap way to check them after touching either end.
- **recovery_test** - three decisions that keep a power path honest after
  something underneath it went wrong: which frame is the television's power
  answer (not another PC's hello behind a stale 0x90), when a standby verify's
  answer is too late to act on, and the search for a port after a display
  arrives with none attached - spaced, bounded, kept while the screen is off,
  closed by any attach, and safe across the tick count wrapping. Caught the
  test's own model calling the search after it had attached, and an end tick
  that gave twelve or thirteen tries depending on whether it was odd. Also a
  poll's three outcomes - acknowledged, refused, and no status at all, which
  is neither - and the soundbar probe that read the third as a soundbar. And
  which restarts were Windows Update's own, against real events from the
  desktop. And which devices are asked their names, one a round, and when a
  remote button is a press rather than a held one's repeat, against the LG's
  Select that went unreleased on 2026-09-30.
- **pipe_test** - that a question on the read-only pipe is answered while a
  command is still running on the command pipe, and that a client that connects
  and says nothing, or never reads its answer, cannot hold up the rest. Links the
  real `PipeServer`.
- **panel_test** - the volume slider let go of while still moving, and the mouse
  taken away in the middle of a drag. Links the real `VolumePanel`, made on a
  desktop that is never shown.
- **home_test** - when a press of a controller's Home button counts: a tap, not a
  hold, not a bounce, not the controller switching off, and once when two
  controllers show the same press. Also where the button is in each controller's
  messages. Links the real `HomeButton`.
- **setup_test** - that "Remove everything" deletes this app's files and nothing
  else, wherever it is run from. Includes the real `CecSetup.cpp` and works in a
  folder of its own in the temp folder.

## The simulator

`sim/` builds the real `CecService.cpp`, `CecDevice.cpp`, and `PipeServer.cpp`
against a simulated adapter, CEC bus, television, and other devices, with the
clock running ten times as fast. Windows' power notices, the tray, sleep, and
wake are played by the test. It keeps its settings under a registry key of its
own and removes it afterwards. The television can be told to treat a second
`<Standby>` as a toggle, to refuse it, to be slow, or never to answer, and the bus
can refuse frames and cut them short.

1. Run `tests\sim\build.cmd`.
2. From Git Bash, `tests/sim/scenarios.sh` plays each named scenario. Most are a
   fault that happened, or was found by the runs below.
3. `tests/sim/fuzz.sh 1 200` plays 200 random sessions, and
   `tests/sim/fuzz.sh 1 200 fuzz2` a wider kind, with other televisions, devices,
   and bus faults. The number is the seed, so a session that fails can be played
   again with `service_sim.exe fuzz2 <seed>`.

A few sessions in a thousand end with the television in the wrong state, where
two faults land together or the set never answers and was changed by its own
remote. Read what happened before calling one a bug.
