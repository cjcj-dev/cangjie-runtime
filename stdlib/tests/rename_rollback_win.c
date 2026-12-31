// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
// Build with x86_64-w64-mingw32-gcc rename_rollback_win.c -o rename.exe.
// Run in a private writable directory on Windows or under Wine.
#include "../libs/std/fs/native/file_system.h"

static int attempts;
static bool failRestore;
static wchar_t backupPath[MAX_PATH];

static BOOL FailRename(void)
{
    SetLastError(++attempts == 1 ? ERROR_ACCESS_DENIED : ERROR_NOT_SAME_DEVICE);
    return FALSE;
}

// Perform the real backup and successful restore, injecting only the rollback failure.
static BOOL MoveBackup(const wchar_t* from, const wchar_t* to)
{
    if (wcscmp(from, L"r\u00e9name\\dst") == 0) {
        assert(wcscpy_s(backupPath, MAX_PATH, to) == 0);
    } else {
        assert(wcscmp(from, backupPath) == 0);
        assert(wcscmp(to, L"r\u00e9name\\dst") == 0);
        if (failRestore) {
            SetLastError(ERROR_SHARING_VIOLATION);
            return FALSE;
        }
    }
    return MoveFileW(from, to);
}

#define MoveFileExW(from, to, flags) FailRename()
#define MoveFileW MoveBackup
#include "../libs/std/fs/native/file_system_win.c"

static void CheckRollback(bool fail)
{
    attempts = 0;
    failRestore = fail;
    FsError* result = CJ_FS_Rename("src", "r\xc3\xa9name\\dst");
    assert(attempts == 2 && result != NULL);
    if (fail) {
        assert(result->rtnCode == -ERROR_SHARING_VIOLATION);
        assert(GetFileAttributesW(L"r\u00e9name\\dst") == INVALID_FILE_ATTRIBUTES);
        char* path = Wchar2Char(backupPath);
        assert(path != NULL && result->msg != NULL && strstr(result->msg, path) != NULL);
        assert(strstr(result->msg, "error 17") != NULL && strstr(result->msg, "error 32") != NULL);
        free(path);
        assert(RemoveDirectoryW(backupPath));
    } else {
        assert(result->rtnCode == -ERROR_NOT_SAME_DEVICE);
        assert(GetFileAttributesW(backupPath) == INVALID_FILE_ATTRIBUTES);
        assert(GetFileAttributesW(L"r\u00e9name\\dst") != INVALID_FILE_ATTRIBUTES);
    }
    free(result->msg);
    FreeFsError(result);
}

int main(void)
{
    assert(CreateDirectoryW(L"src", NULL));
    assert(CreateDirectoryW(L"r\u00e9name", NULL));
    assert(CreateDirectoryW(L"r\u00e9name\\dst", NULL));
    CheckRollback(false);
    CheckRollback(true);
    assert(RemoveDirectoryW(L"r\u00e9name"));
    assert(RemoveDirectoryW(L"src"));
    return 0;
}
