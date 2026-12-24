// Keep the managed instance and all its children in a private Windows job.
// Closing the launcher must never terminate any external 9Router installation.
#define NOMINMAX
#include <windows.h>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

BOOL WINAPI handleSignal(DWORD event) {
    // Let the supervisor receive Ctrl+C and drain the worker first.
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

int main(int argc, char **argv) {
    std::vector<wchar_t> filename(32768);
    if (!GetModuleFileNameW(nullptr, filename.data(), DWORD(filename.size())))
        return 1;
    const auto dir = std::filesystem::path(filename.data()).parent_path();
    const auto node = dir / L"node.exe";
    if (argc > 1 && std::string(argv[1]) == "--headless")
        SetEnvironmentVariableW(L"ANYDRIP_HEADLESS", L"1");
    if (!std::filesystem::exists(node) ||
        !std::filesystem::exists(dir / L"app" / L"supervisor" / L"start.mjs")) {
        std::cerr << "Missing portable runtime. Run the packaging step.\n";
        return 1;
    }
    auto job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info)))
        return 1;
    SetConsoleCtrlHandler(handleSignal, TRUE);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    std::wstring cmd = L"node.exe app/supervisor/start.mjs";
    if (!CreateProcessW(node.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                        dir.c_str(), &startup, &child))
        return 1;
    if (!AssignProcessToJobObject(job, child.hProcess) || ResumeThread(child.hThread) == DWORD(-1)) {
        TerminateProcess(child.hProcess, 1);
        return 1;
    }
    CloseHandle(child.hThread);
    WaitForSingleObject(child.hProcess, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(child.hProcess, &status);
    CloseHandle(child.hProcess);
    CloseHandle(job);
    return int(status);
}
