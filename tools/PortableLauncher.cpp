#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    wchar_t path[32768];
    const DWORD length = GetModuleFileNameW(nullptr, path, 32768);
    if (!length || length >= 32768) return 1;
    const std::wstring self(path, length);
    const auto dir = self.substr(0, self.find_last_of(L"\\/") + 1) + L"app";
    const auto exe = dir + L"\\VideoMagic.exe";
    wchar_t system[MAX_PATH];
    const UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) return 1;
    SetEnvironmentVariableW(L"PATH", (dir + L";" + system).c_str());
    SetEnvironmentVariableW(L"QT_PLUGIN_PATH", (dir + L"\\plugins").c_str());
    SetEnvironmentVariableW(L"QT_QPA_PLATFORM_PLUGIN_PATH", nullptr);
    SetEnvironmentVariableW(L"QT_QPA_PLATFORM", L"windows");
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr,
                        dir.c_str(), &startup, &process)) {
        MessageBoxW(nullptr, L"Cannot start app\\VideoMagic.exe. Extract the entire ZIP first.",
                    L"VideoMagic", MB_OK | MB_ICONERROR);
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
