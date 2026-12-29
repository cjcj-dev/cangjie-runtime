// Build on Windows with libs/std/process/native/process_ffi_win.c.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include "../libs/std/process/native/process_ffi.h"

extern int64_t CJ_OS_GetStartTimeFromUnixEpoch(int32_t pid);
extern int8_t CJ_OS_GetProcessAliveStatus(int32_t pid, int64_t lastTime);

static int CheckExit(DWORD code)
{
    char path[MAX_PATH];
    char command[] = "child wait";
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION child;
    startup.cb = sizeof(startup);
    if (!GetModuleFileNameA(NULL, path, sizeof(path)) ||
        !CreateProcessA(path, command, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup, &child)) {
        return 1;
    }
    CloseHandle(child.hThread);
    int32_t pid = (int32_t)child.dwProcessId;
    int64_t start = CJ_OS_GetStartTimeFromUnixEpoch(pid);
    int failed = start < 0 || CJ_OS_GetProcessAliveStatus(pid, start) != PROCESS_STATUS_ALIVE;
    // Retain the process object after termination so its exit code remains queryable.
    DWORD status;
    if (!TerminateProcess(child.hProcess, code) || WaitForSingleObject(child.hProcess, 5000) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess, &status) || status != code ||
        CJ_OS_GetProcessAliveStatus(pid, start) != PROCESS_STATUS_NOT_EXIST) {
        failed = 1;
    }
    CloseHandle(child.hProcess);
    printf("exit %lu: %s\n", code, failed ? "FAIL" : "PASS");
    return failed;
}

int main(void)
{
    return CheckExit(0) | CheckExit(STILL_ACTIVE);
}
