// What "Remove everything" deletes.
//
// Uses the real CecSetup.cpp, included whole, against a folder made for the
// purpose in the temp folder. Nothing outside that folder is touched: the calls
// that schedule work for the next restart are switched off below.
#include <windows.h>

#define MoveFileExW(...) (TRUE)
#define wWinMain SetupMain
#include "../CecSetup/CecSetup.cpp"
#undef wWinMain

#include <cstdio>

static int failures = 0;
static void Expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "pass" : "FAIL", what);
    if (!ok) ++failures;
}
static void Make(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}
static bool There(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}
static void Finish(const std::wstring& dir) {
    std::wstring a = L"setup", b = L"/finish", c = L"0", d = dir;
    wchar_t* argv[] = {a.data(), b.data(), c.data(), d.data()};
    FinishRemoval(4, argv);
}

int main() {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"CecSetupTest" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(root.c_str(), nullptr);
    const wchar_t* ours[] = {L"CecService.exe", L"CecTray.exe", L"CecTest.exe",
                             L"Uninstall.exe", L"CecTray.exe.old"};

    // The ordinary case: a folder with nothing else in it goes altogether.
    const std::wstring own = root + L"\\own";
    CreateDirectoryW(own.c_str(), nullptr);
    for (const wchar_t* name : ours) Make(own + L"\\" + name);
    Finish(own);
    Expect(!There(own), "the install folder is gone");

    // Uninstall.exe copied to the desktop, say, and run from there.
    const std::wstring shared = root + L"\\shared";
    const std::wstring elsewhere = root + L"\\elsewhere";
    CreateDirectoryW(shared.c_str(), nullptr);
    CreateDirectoryW((shared + L"\\Photos").c_str(), nullptr);
    CreateDirectoryW(elsewhere.c_str(), nullptr);
    for (const wchar_t* name : ours) Make(shared + L"\\" + name);
    Make(shared + L"\\Thesis.docx");
    Make(shared + L"\\Photos\\One.jpg");
    Make(elsewhere + L"\\Two.jpg");
    const std::wstring link = L"cmd /c mklink /J \"" + shared + L"\\Link\" \"" + elsewhere + L"\" >nul";
    _wsystem(link.c_str());
    Finish(shared);
    Expect(There(shared + L"\\Thesis.docx"), "somebody's own file beside it is kept");
    Expect(There(shared + L"\\Photos\\One.jpg"), "and what is in their folders");
    Expect(There(elsewhere + L"\\Two.jpg"), "and what a link in it leads to");
    Expect(!There(shared + L"\\CecTray.exe"), "while this app's files are gone");

    RemoveDirectoryW((shared + L"\\Link").c_str());
    _wsystem((L"rmdir /s /q \"" + root + L"\"").c_str());
    std::printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
    return failures ? 1 : 0;
}
