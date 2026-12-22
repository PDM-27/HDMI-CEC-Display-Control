// Forced in front of the service's real sources (cl /FI) when they are built
// for the simulator, so that not one line of them has to change to be tested.
//
// Everything the service would do to this PC goes somewhere harmless instead:
// its registry key becomes a volatile one under HKCU, its pipes and events get
// other names, the Service Control Manager is a stub, and the clock runs
// kSimSpeed times faster than the wall. The log goes wherever ProgramData
// points, which the simulator sets before the service starts.
#pragma once

#include <windows.h>
#include <dbt.h>
#include <powrprof.h>
#include <sddl.h>
#include <setupapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

constexpr int kSimSpeed = 10;

DWORD SimTick();
void SimSleep(DWORD ms);
DWORD SimWaitOne(HANDLE handle, DWORD ms);
DWORD SimWaitMany(DWORD count, const HANDLE* handles, BOOL all, DWORD ms);
HKEY SimHive();
HANDLE SimCreateEvent(LPSECURITY_ATTRIBUTES security, BOOL manual, BOOL set,
                      LPCWSTR name);
HANDLE SimCreatePipe(LPCWSTR name, DWORD open, DWORD mode, DWORD instances,
                     DWORD out, DWORD in, DWORD timeout,
                     LPSECURITY_ATTRIBUTES security);
HANDLE SimOpenFile(LPCWSTR name, DWORD access, DWORD share,
                   LPSECURITY_ATTRIBUTES security, DWORD how, DWORD flags,
                   HANDLE templateFile);
SERVICE_STATUS_HANDLE SimRegisterHandler(LPCWSTR name, LPHANDLER_FUNCTION_EX fn,
                                         LPVOID context);
BOOL SimSetStatus(SERVICE_STATUS_HANDLE handle, LPSERVICE_STATUS status);
HPOWERNOTIFY SimRegisterPower(HANDLE recipient, LPCGUID guid, DWORD flags);
LONG SimPowerInformation(POWER_INFORMATION_LEVEL level, PVOID in, ULONG inSize,
                         PVOID out, ULONG outSize);

#ifndef SIM_WORLD   // the simulator itself sees the real ones
#define GetTickCount SimTick
#define Sleep SimSleep
#define WaitForSingleObject SimWaitOne
#define WaitForMultipleObjects SimWaitMany
#undef HKEY_LOCAL_MACHINE
#define HKEY_LOCAL_MACHINE SimHive()
#undef CreateEventW
#define CreateEventW SimCreateEvent
#undef CreateNamedPipeW
#define CreateNamedPipeW SimCreatePipe
#undef CreateFileW
#define CreateFileW SimOpenFile
#define RegisterServiceCtrlHandlerExW SimRegisterHandler
#define SetServiceStatus SimSetStatus
#define RegisterPowerSettingNotification SimRegisterPower
#define UnregisterPowerSettingNotification(h) (TRUE)
#define RegisterDeviceNotificationW(a, b, c) (nullptr)
#define CallNtPowerInformation SimPowerInformation
#define wmain ServiceWmain
// Every timed lock in the service is written as std::chrono::milliseconds(n).
#define milliseconds(n) microseconds(static_cast<long long>(n) * 1000 / kSimSpeed)
#endif
