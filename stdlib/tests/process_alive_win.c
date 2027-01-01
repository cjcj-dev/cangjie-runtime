// Build on Windows with libs/std/process/native/process_ffi_win.c.
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include "../libs/std/process/native/process_ffi.h"

extern int64_t CJ_OS_GetStartTimeFromUnixEpoch(int32_t pid);
extern int8_t CJ_OS_GetProcessAliveStatus(int32_t pid, int64_t lastTime);
typedef struct ExitInfo {
    int64_t exitCode;
    bool error;
} ExitInfo;
extern int32_t CJ_OS_TerminateByHandle(HANDLE handle);
extern ExitInfo* CJ_OS_WaitSubProcessExit(HANDLE handle);
extern int32_t CJ_OS_WaitSubProcessExitTimeout(HANDLE handle, uint32_t timeout, int64_t* code);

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

static int CheckOwnedHandle(void)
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
    int64_t code = -1;
    int failed = CJ_OS_TerminateByHandle(NULL) != -1 || CJ_OS_TerminateByHandle(INVALID_HANDLE_VALUE) != -1 ||
        CJ_OS_WaitSubProcessExitTimeout(child.hProcess, 0, &code) != 0 || code != -1 ||
        CJ_OS_TerminateByHandle(child.hProcess) != 0 ||
        CJ_OS_WaitSubProcessExitTimeout(child.hProcess, 5000, &code) != 1 || code != 1;
    if (failed) {
        TerminateProcess(child.hProcess, 1);
    } else {
        ExitInfo* info = CJ_OS_WaitSubProcessExit(child.hProcess);
        failed = !info || info->error || info->exitCode != 1 || CJ_OS_TerminateByHandle(child.hProcess) != 1;
        free(info);
    }
    CloseHandle(child.hProcess);
    printf("owned handle: %s\n", failed ? "FAIL" : "PASS");
    return failed;
}

int main(void)
{
    return CheckExit(0) | CheckExit(STILL_ACTIVE) | CheckOwnedHandle();
}
