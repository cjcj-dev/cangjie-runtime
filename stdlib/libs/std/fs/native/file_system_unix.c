/*
 * Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
 * This source file is part of the Cangjie project, licensed under Apache-2.0
 * with Runtime Library Exception.
 *
 * See https://cangjie-lang.cn/pages/LICENSE for license information.
 */

#include <limits.h>
#include <sys/types.h>
#include "file_system.h"
#include <string.h>
#include "wasi_realpath.h"
#include "../../checked_buffer.h"

/* glibc hides O_PATH behind __USE_GNU, but its numeric constant __O_PATH is
 * visible unconditionally once <fcntl.h> has been included above (via
 * file_system.h), so the mapping must sit after the includes. _GNU_SOURCE is
 * deliberately NOT used: it would select the GNU strerror_r (returning char*)
 * and silently break CJ_FS_ErrmesGet, which expects the XSI variant
 * (returning int). */
#if !defined(O_PATH) && defined(__O_PATH)
#define O_PATH __O_PATH
#endif

static int64_t BuildSubPath(char* dirPath, const int64_t pathLen, const char* subName);
static FsError* GetErrnoResult(void);
static char* CJ_FS_ErrmesGet(int errnoValue);

/*
 * FileInfo
 */
static inline bool IsSlash(char c)
{
    return c == SLASH;
}

static inline int SysMkdir(const char* path, mode_t mode)
{
    return mkdir(path, mode);
}

static int64_t SaturatingAddSize(int64_t total, int64_t delta)
{
    if (delta <= 0) {
        return total;
    }
    if (total > INT64_MAX - delta) {
        return INT64_MAX;
    }
    return total + delta;
}

/* If get get directory size faied, return 0. */
static int64_t GetDirectorySize(char* dirPath, int64_t pathLen)
{
    if (pathLen < 0 || pathLen > MAX_PATH_LEN) {
        return 0;
    }
    int64_t totalSize = 0;
    struct stat statbuf;
    if (lstat(dirPath, &statbuf) < 0) {
        return 0;
    }
    DIR* dirPtr = opendir(dirPath);
    if (dirPtr == NULL) {
        return 0;
    }
    totalSize = SaturatingAddSize(totalSize, (int64_t)statbuf.st_size);
    struct dirent* dirInfo = NULL;
    dirPath[pathLen] = SLASH;
    while ((dirInfo = readdir(dirPtr)) != NULL) {
        int64_t newPathLen = BuildSubPath(dirPath, pathLen, dirInfo->d_name);
        if (newPathLen < 0) {
            continue;
        }
        if (lstat(dirPath, &statbuf) < 0) {
            break;
        }
        if (S_ISDIR(statbuf.st_mode)) {
            totalSize = SaturatingAddSize(totalSize, GetDirectorySize(dirPath, newPathLen));
        } else {
            totalSize = SaturatingAddSize(totalSize, (int64_t)statbuf.st_size);
        }
    }
    (void)closedir(dirPtr);
    return totalSize;
}

extern int64_t CJ_FS_PathSize(const char* path)
{
    struct stat buf;
    int64_t ret = lstat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    if (S_ISDIR(buf.st_mode)) {
        char cPath[MAX_PATH_LEN + 1] = {0};
        int64_t pathLen = (int64_t)strlen(path);
        if (!CJStdCopy(cPath, MAX_PATH_LEN, path, (size_t)pathLen)) {
            return -1;
        }
        int64_t res = GetDirectorySize(cPath, pathLen);
        return res;
    } else {
        return buf.st_size;
    }
}

extern int64_t CJ_FS_GetCreationTime(const char* path)
{
    struct stat buf;
    int64_t ret = stat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return buf.st_ctime;
}

extern int64_t CJ_FS_GetLastAccessTime(const char* path)
{
    struct stat buf;
    int64_t ret = stat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return buf.st_atime;
}

extern int64_t CJ_FS_GetLastModificationTime(const char* path)
{
    struct stat buf;
    int64_t ret = stat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return buf.st_mtime;
}

extern int8_t CJ_FS_Exists(const char* path)
{
    struct stat buf;
    int ret = lstat(path, &buf);
    return (int8_t)ret;
}

extern int8_t CJ_FS_IsLink(const char* path)
{
    struct stat buf;
    int64_t ret = lstat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return (S_ISLNK(buf.st_mode) ? 1 : 0);
}

extern int8_t CJ_FS_IsFile(const char* path)
{
    struct stat buf;
    int64_t ret = lstat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return (S_ISREG(buf.st_mode) ? 1 : 0);
}

extern int8_t CJ_FS_IsDir(const char* path)
{
    struct stat buf;
    int64_t ret = lstat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return (S_ISDIR(buf.st_mode) ? 1 : 0);
}

/*
 * Path
 */
extern FsError* CJ_FS_Link(const char* linkPath, const char* originPath)
{
    if (link(originPath, linkPath) != 0) {
        return GetErrnoResult();
    }
    return GetDefaultResult();
}

extern FsError* CJ_FS_SymLink(const char* linkPath, const char* originPath)
{
    if (symlink(originPath, linkPath) != 0) {
        return GetErrnoResult();
    }
    return GetDefaultResult();
}

/**
 * If this function succeeds, the `rtnCode` is zero and the `msg` is the target path.
 * If this function fails, the `rtnCode` is negative and the `msg` is the error message.
 */
extern FsError* CJ_FS_ReadLink(const char* path)
{
    char* target = (char*)calloc(MAX_PATH_LEN + 1, sizeof(char));
    if (target == NULL) {
        return NULL;
    }

    ssize_t len = readlink(path, target, MAX_PATH_LEN);
    if (len < 0) {
        free(target);
        return GetErrnoResult();
    }
    target[len] = '\0';

    FsError* result = (FsError*)malloc(sizeof(FsError));
    if (result == NULL) {
        free(target);
        return NULL;
    }
    result->rtnCode = 0;
    result->msg = target;
    return result;
}

/**
 * If this function succeeds, the `rtnCode` is the length of `realPath` and the `msg` is a null pointer.
 * If this function fails, the `rtnCode` is negative and the `msg` is the error message.
 */
/**
 * If this function succeeds, returns the length of `realPath` (> 0) with out->msg == NULL.
 * If this function fails, returns -errno (< 0) and writes error details to `out`.
 */
extern int64_t CJ_FS_NormalizePathInto(const char* path, char* realPath, FsError* out)
{
    const char* res = realpath(path, realPath);
    if (res == NULL) {
        int savedErrno = errno;
        if (out != NULL) {
            out->rtnCode = -savedErrno;
            out->msg = CJ_FS_ErrmesGet(savedErrno);
        }
        return -savedErrno;
    }
    int64_t len = (int64_t)strlen(realPath);
    if (out != NULL) {
        out->rtnCode = len;
        out->msg = NULL;
    }
    return len;
}

extern FsError* CJ_FS_NormalizePath(const char* path, char* realPath)
{
    // path normalization
    const char* res = realpath(path, realPath);
    if (res == NULL) {
        return GetErrnoResult();
    }
    int64_t len = (int64_t)strlen(realPath);
    FsError* result = (FsError*)malloc(sizeof(FsError));
    if (result == NULL) {
        return NULL;
    }
    result->rtnCode = len;
    result->msg = NULL;
    return result;
}

extern int8_t CJ_FS_IsFileORLinkToFile(const char* path)
{
    struct stat buf;
    int64_t ret = stat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return (S_ISREG(buf.st_mode) ? 1 : 0);
}

extern int8_t CJ_FS_IsDirORLinkToFDir(const char* path)
{
    struct stat buf;
    int64_t ret = stat(path, &buf);
    if (ret < 0) {
        return -1;
    }
    return (S_ISDIR(buf.st_mode) ? 1 : 0);
}

static int8_t CheckUnixModePermission(const struct stat* buf, mode_t usrBit, mode_t grpBit, mode_t othBit)
{
#ifdef __wasi__
    (void)grpBit;
    (void)othBit;
    return (int8_t)((buf->st_mode & usrBit) != 0);
#else
    uid_t euid = geteuid();
    if (euid == buf->st_uid) {
        return (int8_t)((buf->st_mode & usrBit) != 0);
    }
    if (euid == 0) {
        if (usrBit == S_IXUSR) {
            return (int8_t)((buf->st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
        }
        return 1;
    }
    if (getegid() == buf->st_gid) {
        return (int8_t)((buf->st_mode & grpBit) != 0);
    }
    int ngroups = getgroups(0, NULL);
    if (ngroups > 0) {
        gid_t* groups = (gid_t*)malloc((size_t)ngroups * sizeof(gid_t));
        if (groups != NULL) {
            int n = getgroups(ngroups, groups);
            for (int i = 0; i < n; i++) {
                if (groups[i] == buf->st_gid) {
                    free(groups);
                    return (int8_t)((buf->st_mode & grpBit) != 0);
                }
            }
            free(groups);
        }
    }
    return (int8_t)((buf->st_mode & othBit) != 0);
#endif
}

extern int8_t CJ_FS_CanRead(const char* path)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    return CheckUnixModePermission(&buf, S_IRUSR, S_IRGRP, S_IROTH);
}

extern int8_t CJ_FS_CanExecute(const char* path)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    return CheckUnixModePermission(&buf, S_IXUSR, S_IXGRP, S_IXOTH);
}

extern int8_t CJ_FS_IsReadOnly(const char* path)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    return (int8_t)(CheckUnixModePermission(&buf, S_IRUSR, S_IRGRP, S_IROTH) &&
                    !CheckUnixModePermission(&buf, S_IWUSR, S_IWGRP, S_IWOTH));
}

extern int8_t CJ_FS_CanWrite(const char* path)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    return CheckUnixModePermission(&buf, S_IWUSR, S_IWGRP, S_IWOTH);
}

extern int8_t CJ_FS_SetExecutable(const char* path, bool executable)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    mode_t m = buf.st_mode;
    bool isExecutable = ((m | S_IXUSR) == m);
    if ((isExecutable && !executable) || (!isExecutable && executable)) {
        m = m ^ S_IXUSR;
    }
    return Chmod(path, m);
}

extern int8_t CJ_FS_SetReadable(const char* path, bool readable)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    mode_t m = buf.st_mode;
    bool isReadable = ((m | S_IRUSR) == m);
    if ((isReadable && !readable) || (!isReadable && readable)) {
        m = m ^ S_IRUSR;
    }
    return Chmod(path, m);
}

extern int8_t CJ_FS_SetWritable(const char* path, bool writable)
{
    struct stat buf;
    if (stat(path, &buf) < 0) {
        return -1;
    }
    mode_t m = buf.st_mode;
    bool isWritable = ((m | S_IWUSR) == m);
    if ((isWritable && !writable) || (!isWritable && writable)) {
        m = m ^ S_IWUSR;
    }
    return Chmod(path, m);
}

extern int8_t CJ_FS_ISDirEmpty(const char* path)
{
    DIR* dirPtr = opendir(path);
    if (dirPtr == NULL) {
        return -1;
    }
    int8_t res = 0;
    for (;;) {
        errno = 0;
        struct dirent* ent = readdir(dirPtr);
        if (ent == NULL) {
            if (errno != 0) {
                res = -1;
            }
            break;
        }
        const char* entryName = ent->d_name;
        if ((strcmp(".", entryName) == 0) || (strcmp("..", entryName) == 0)) {
            continue;
        }
        res = 1;
        break;
    }
    (void)closedir(dirPtr);

    return res;
}

extern char* CJ_FS_GetDirHandleAndFirstFile(const char* path, uintptr_t* hd)
{
    if (path == NULL || hd == NULL) {
        return NULL;
    }
    DIR* dirPtr = opendir(path);
    if (dirPtr == NULL) {
        return NULL;
    }
    *hd = (uintptr_t)dirPtr;
    return NULL;
}

extern char* CJ_FS_ReadDirHandle(uintptr_t handle)
{
    if (handle == 0) {
        return NULL;
    }
    struct dirent* dirInfo = readdir((DIR*)handle);
    if (dirInfo == NULL) {
        return NULL;
    }
    if ((strcmp(".", dirInfo->d_name) == 0) || (strcmp("..", dirInfo->d_name) == 0)) {
        return CJ_FS_ReadDirHandle(handle);
    }

    return strdup(dirInfo->d_name);
}

extern void CJ_FS_CloseDirHandle(uintptr_t handle)
{
    if (handle != 0) {
        (void)closedir((DIR*)handle);
    }
}

extern FsError* CJ_FS_DirCreateRecursive(char* path)
{
    int pathLen = (int)strlen(path);
    for (int i = 1; i < pathLen; i++) {
        if (IsSlash(path[i])) {
            path[i] = '\0';
            if (SysMkdir(path, DEF_DIR_MODE) != 0 && errno != EEXIST) {
                return GetErrnoResult();
            }
            path[i] = SLASH;
        }
    }
    if (pathLen > 0 && SysMkdir(path, DEF_DIR_MODE) != 0 && errno != EEXIST) {
        return GetErrnoResult();
    }
    return GetDefaultResult();
}

extern FsError* CJ_FS_DirCreate(const char* path)
{
    if (SysMkdir(path, DEF_DIR_MODE) != 0) {
        return GetErrnoResult();
    }
    FsError* result = GetDefaultResult();
    return result;
}

/*
 * Path normalization for no-follow semantics. POSIX resolves a trailing slash
 * as an appended '.' (e.g. "link/" is "link/.") , which makes lstat/opendir
 * follow the symlink. Strip trailing slashes (except for the root) and
 * trailing "/." pairs so the final component is always handled as the link
 * itself. Returns a malloc'ed copy on success (caller frees), NULL with errno
 * set on failure.
 */
static char* NormalizeNoFollowPath(const char* path)
{
    if (path == NULL) {
        errno = EINVAL;
        return NULL;
    }
    size_t len = strlen(path);
    if (len == 0 || len > MAX_PATH_LEN) {
        errno = (len == 0) ? EINVAL : ENAMETOOLONG;
        return NULL;
    }
    char* norm = (char*)malloc(len + 1);
    if (norm == NULL) {
        return NULL;
    }
    if (!CJStdCopy(norm, len + 1, path, len + 1)) {
        free(norm);
        errno = EINVAL;
        return NULL;
    }
    for (;;) {
        len = strlen(norm);
        if (len == 1 && norm[0] == SLASH) {
            break; // keep the root as-is
        }
        // Strip trailing slashes, keeping at least one character.
        size_t end = len;
        while (end > 1 && norm[end - 1] == SLASH) {
            end--;
        }
        if (end != len) {
            norm[end] = '\0';
            continue;
        }
        // Strip a trailing "/." ("/." itself collapses to the root "/").
        if (end >= 2 && norm[end - 1] == '.' && norm[end - 2] == SLASH) {
            if (end == 2) {
                norm[0] = SLASH;
                norm[1] = '\0';
            } else {
                norm[end - 2] = '\0';
            }
            continue;
        }
        break; // stable
    }
    return norm;
}

/*
 * Open a directory relative to parentFd, refusing to follow a symlink for the
 * final component. Leaf names obtained via readdir never end with a slash,
 * so O_NOFOLLOW is effective here.
 */
static int OpenDirNoFollow(int parentFd, const char* name)
{
    return openat(parentFd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

/*
 * Recursively remove the entry named `base` under `parentFd`. All operations
 * are relative to file descriptors (openat/fdopendir/unlinkat), so a symlink
 * swapped into place between the check and the use cannot redirect the
 * deletion outside the tree. unlinkat never follows symlinks: symlinks are
 * removed as links themselves. Returns 0 on success (entry gone), otherwise
 * the errno of the first failure.
 */
/*
 * Upper bound on directory rescans inside RemoveTreeAt when rmdir keeps
 * reporting ENOTEMPTY because entries are concurrently re-created.
 */
#define REMOVE_TREE_MAX_RESCANS 32

static int RemoveTreeAt(int parentFd, const char* base)
{
    // Try to unlink first: this covers regular files, symlinks and other
    // non-directory entries, and never follows symlinks.
    if (unlinkat(parentFd, base, 0) == 0) {
        return 0;
    }
    int unlinkErr = errno;
    if (unlinkErr == ENOENT) {
        return 0; // removed concurrently: idempotent success
    }
    // The entry is (probably) a directory: Linux reports EISDIR when unlinking
    // a directory, while macOS may report EPERM or EACCES.
    if (unlinkErr != EISDIR && unlinkErr != EPERM && unlinkErr != EACCES) {
        return unlinkErr;
    }

    // Re-open the entry as a directory relative to parentFd, refusing to
    // follow symlinks: if the entry was swapped for a symlink or a plain file
    // meanwhile, openat fails with ELOOP or ENOTDIR and the original unlink
    // error is reported without deleting anything outside the tree.
    int dirFd = OpenDirNoFollow(parentFd, base);
    if (dirFd < 0) {
        int openErr = errno;
        if (openErr == ENOENT) {
            return 0; // removed concurrently
        }
        if (openErr == ELOOP || openErr == ENOTDIR) {
            return unlinkErr; // swapped to a symlink/file: fail, do not delete
        }
        return openErr;
    }

    // Remove all children relative to dirFd, then remove the directory itself.
    // If rmdir reports ENOTEMPTY (entries were created concurrently or readdir
    // ordering changed), scan again and retry, bounded to avoid spinning if an
    // attacker keeps re-populating the directory.
    //
    // Each pass snapshots the child names and releases the scanning DIR before
    // recursing: recursing while this level's DIR is still open would keep two
    // descriptors alive per depth level and exhaust the descriptor limit on
    // deep trees (EMFILE), so the scan fd is held only while collecting names
    // and the recursion peak is one anchor fd per level, matching Go
    // os.RemoveAll. Opening "." relative to dirFd yields a fresh file
    // description positioned at the start, so every rescan observes the full
    // directory without rewinding a shared offset.
    int firstErr = 0;
    int rescans = 0;
    for (;;) {
        int scanFd = OpenDirNoFollow(dirFd, ".");
        if (scanFd < 0) {
            if (firstErr == 0) {
                firstErr = errno;
            }
            break;
        }
        DIR* dir = fdopendir(scanFd); // takes ownership of the fd it wraps
        if (dir == NULL) {
            int dirErr = errno;
            (void)close(scanFd);
            if (firstErr == 0) {
                firstErr = dirErr;
            }
            break;
        }

        // Collect the child names, then close the DIR before any recursion.
        size_t nameCap = 16;
        size_t nameCount = 0;
        char** names = (char**)malloc(nameCap * sizeof(char*));
        int scanErr = 0;
        if (names == NULL) {
            scanErr = ENOMEM;
        } else {
            struct dirent* entry = NULL;
            errno = 0;
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                    continue;
                }
                if (nameCount == nameCap) {
                    size_t newCap = nameCap * 2;
                    char** grown = (char**)realloc(names, newCap * sizeof(char*));
                    if (grown == NULL) {
                        scanErr = ENOMEM;
                        break;
                    }
                    names = grown;
                    nameCap = newCap;
                }
                names[nameCount] = strdup(entry->d_name);
                if (names[nameCount] == NULL) {
                    scanErr = ENOMEM;
                    break;
                }
                nameCount++;
                errno = 0; // readdir reports errors via errno when returning NULL
            }
            if (scanErr == 0 && errno != 0) {
                scanErr = errno; // readdir failed
            }
        }
        (void)closedir(dir);

        if (scanErr == 0) {
            for (size_t i = 0; i < nameCount; i++) {
                int childRet = RemoveTreeAt(dirFd, names[i]);
                if (childRet != 0 && firstErr == 0) {
                    firstErr = childRet;
                }
            }
        } else if (firstErr == 0) {
            firstErr = scanErr;
        }
        for (size_t i = 0; i < nameCount; i++) {
            free(names[i]);
        }
        free(names);
        if (scanErr != 0) {
            break; // could not enumerate the directory
        }

        if (unlinkat(parentFd, base, AT_REMOVEDIR) == 0 || errno == ENOENT) {
            break; // directory removed (or vanished)
        }
        int rmdirErr = errno;
        if (rmdirErr != ENOTEMPTY || firstErr != 0) {
            if (firstErr == 0) {
                firstErr = rmdirErr;
            }
            break;
        }
        // ENOTEMPTY with no prior error: scan again and keep removing.
        if (++rescans > REMOVE_TREE_MAX_RESCANS) {
            firstErr = rmdirErr; // directory keeps being re-populated
            break;
        }
    }
    (void)close(dirFd);
    return firstErr;
}

/*
 * Top-level entry for recursive removal. `path` must already be normalized
 * by NormalizeNoFollowPath (no trailing '/' or '/.'). The entry itself is
 * first removed by name (unlink never follows the final symlink component
 * and only needs write+search permission on the parent); only directories
 * fall through to the fd-anchored recursion, where just the parent component
 * is resolved by path (as in Go and Rust) and the tree itself is touched
 * exclusively through file descriptors. Returns 0 on success, otherwise the
 * errno to report.
 */
static int RemoveTree(const char* path)
{
    if (strcmp(path, "/") == 0) {
        return EINVAL; // refuse to remove the root directory
    }

    // Split the path into the parent directory and the base name.
    char parentBuf[MAX_PATH_LEN + 1] = {0};
    const char* base = NULL;
    const char* lastSlash = strrchr(path, SLASH);
    if (lastSlash == NULL) {
        base = path;
        parentBuf[0] = '.';
    } else if (lastSlash == path) {
        base = path + 1;
        parentBuf[0] = SLASH;
    } else {
        size_t parentLen = (size_t)(lastSlash - path);
        if (!CJStdCopy(parentBuf, sizeof(parentBuf), path, parentLen)) {
            return EINVAL;
        }
        parentBuf[parentLen] = '\0';
        base = lastSlash + 1;
    }
    if (base[0] == '\0' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
        return EINVAL; // refuse '.', '..' and an empty base name
    }

    /*
     * Fast path, mirroring Go os.RemoveAll: try removing the entry by name
     * first. unlink() needs only write+search permission on the parent
     * directory, which keeps the historical permission contract for regular
     * files (a parent that is writable but not readable must still allow
     * removing a plain file from it), and it never follows the final symlink
     * component, so the no-follow security guarantees are unaffected. Only
     * when the entry turns out to be a directory (EISDIR on Linux, EPERM or
     * EACCES on macOS) does the fd-anchored recursive machinery below run.
     */
    if (unlink(path) == 0) {
        return 0;
    }
    int unlinkErr = errno;
    if (unlinkErr == ENOENT) {
        return ENOENT; // keep the documented contract: a missing path is an error
    }
    if (unlinkErr != EISDIR && unlinkErr != EPERM && unlinkErr != EACCES) {
        return unlinkErr;
    }

#ifdef O_PATH
    /*
     * Open the parent as a path-anchor only: O_PATH does not acquire read
     * permission on the directory, so a parent that is writable and
     * searchable but not readable (mode 0300) still allows removing a child
     * directory tree, exactly as the path-based implementation did. The tree
     * itself is still opened O_RDONLY while walking, unchanged. O_PATH fds
     * are valid anchors for fstatat/unlinkat/openat, keeping all fd-anchored
     * security guarantees. O_PATH is a Linux extension; platforms without it
     * (macOS) keep the O_RDONLY fallback.
     */
    int parentFd = open(parentBuf, O_PATH | O_DIRECTORY | O_CLOEXEC);
#else
    int parentFd = open(parentBuf, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
    if (parentFd < 0) {
        return errno;
    }

    // Pre-check existence with an fd-relative lstat so that a missing path is
    // still reported as an error, without re-introducing path-based TOCTOU.
    struct stat st;
    if (fstatat(parentFd, base, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        int savedErrno = errno;
        (void)close(parentFd);
        return savedErrno;
    }

    int rc = RemoveTreeAt(parentFd, base);
    (void)close(parentFd);
    return rc;
}

#ifdef __wasi__
static int CreateWasiTemp(char* path, bool directory)
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
    static const char templateSuffix[] = "XXXXXX";
    const size_t suffixLength = sizeof(templateSuffix) - 1;
    size_t length = path == NULL ? 0 : strlen(path);
    if (length < suffixLength || strcmp(path + length - suffixLength, templateSuffix) != 0) {
        errno = EINVAL;
        return -1;
    }

    char* suffix = path + length - suffixLength;
    for (unsigned int attempt = 0; attempt < 256; ++attempt) {
        unsigned char randomBytes[sizeof(templateSuffix) - 1];
        if (getentropy(randomBytes, sizeof(randomBytes)) != 0) {
            return -1;
        }
        for (size_t i = 0; i < suffixLength; ++i) {
            suffix[i] = alphabet[randomBytes[i] % (sizeof(alphabet) - 1)];
        }
        int result = directory ? mkdir(path, 0700) : open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (result >= 0 || errno != EEXIST) {
            return result;
        }
    }
    return -1;
}
#endif

extern bool CJ_FS_CreateTempDir(char* path)
{
    // The input path is in a format of "<parent-path>/tmpDirXXXXXX"
#ifdef __wasi__
    return CreateWasiTemp(path, true) == 0;
#else
    return mkdtemp(path) != NULL;
#endif
}

/* Copy symbolic link */
extern int8_t CJ_FS_CopyLink(char* linkName1, char* linkName2)
{
    char buf[MAX_PATH_LEN] = "";
    ssize_t len = readlink(linkName1, buf, sizeof(buf) - 1);
    if (len == -1) {
        return -1;
    }
    buf[len] = '\0';
    if (symlink(buf, linkName2) != 0) {
        return -1;
    }
    return 0;
}

/* Copy file */
static ssize_t WriteAll(int fd, char* buf, ssize_t len)
{
    ssize_t sts = 0;
    while (sts < len) {
        ssize_t written = write(fd, buf + sts, (size_t)(len - sts));
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (written == 0) {
            errno = EIO;
            return -1;
        }
        sts += written;
    }
    return sts;
}

/* WASI Preview 1 has no Unix permission bits, so a copy there carries only the content. */
static int ApplyFileMode(int fd, mode_t mode)
{
#ifdef __wasi__
    (void)fd;
    (void)mode;
    return 0;
#else
    return fchmod(fd, mode);
#endif
}

/*
 * Copy the content of one regular file to another, applying the source
 * permissions (including the set-user-ID, set-group-ID and sticky bits, per
 * the documented inheritance) to the destination. For a freshly created
 * destination this keeps the mode handed to open(2), narrowed by the process
 * umask, with the source set-id bits restored after the copy (open(2) does
 * not preserve them on creation). When noFollowSrc is set, a symbolic link
 * source is rejected (O_NOFOLLOW). When exclusive is set, the destination is
 * created atomically with O_EXCL and an existing destination fails the copy
 * (no-overwrite guarantee). The destination is always probe-created with
 * O_EXCL; on EEXIST (overwrite mode) it is reopened without O_CREAT,
 * required to be a regular file, converged to the source regular permission
 * bits before the truncate, truncated to drop the stale content, and the
 * set-id bits are restored after the write, so neither the stale content nor
 * the new content is exposed under the destination's previous mode.
 * Both endpoints are required to be regular files.
 */
static FsError* CopyFileWithSourceMode(const char* srcPath, const char* dstPath, bool noFollowSrc,
    bool exclusive);

/*
 * Close both descriptors (if open) and build the FsError result from the
 * saved errno, so intermediate close() calls cannot clobber the error.
 */
static FsError* CopyFailResult(int fd1, int fd2, int savedErrno)
{
    if (fd1 >= 0) {
        (void)close(fd1);
    }
    if (fd2 >= 0) {
        (void)close(fd2);
    }
    errno = savedErrno;
    return GetErrnoResult();
}

static FsError* CopyFileWithSourceMode(const char* srcPath, const char* dstPath, bool noFollowSrc,
    bool exclusive)
{
    char buf[BUF_SIZE];

    // O_NONBLOCK keeps a FIFO swapped in for the source (TOCTOU) from
    // blocking the open; the regular-file check below rejects it.
    int fd1 = open(srcPath, O_RDONLY | O_NONBLOCK | O_CLOEXEC | (noFollowSrc ? O_NOFOLLOW : 0));
    if (fd1 < 0) {
        return GetErrnoResult();
    }

    struct stat info;
    if (fstat(fd1, &info) != 0) {
        return CopyFailResult(fd1, -1, errno);
    }
    if (!S_ISREG(info.st_mode)) {
        // A non-regular object does not set errno; use an explicit code so
        // the failure cannot degrade into rtnCode == 0 (fail-open).
        return CopyFailResult(fd1, -1, EINVAL);
    }
    // Never expose partial contents with set-ID bits, even for privileged
    // writers whose writes do not automatically clear them. Restore the
    // source mode after success, respecting umask for new destinations.
    mode_t mode = info.st_mode & 07777;
    mode_t writeMode = mode & ~(S_ISUID | S_ISGID);
    bool overwritten = false;
    int fd2 = open(dstPath, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, writeMode);
    if (fd2 < 0) {
        if (exclusive || errno != EEXIST) {
            return CopyFailResult(fd1, -1, errno);
        }
        overwritten = true;
        // Overwrite mode: reopen the pre-existing destination without
        // O_CREAT. O_NONBLOCK keeps a FIFO destination from blocking the
        // open; the regular-file check below rejects it either way.
        fd2 = open(dstPath, O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (fd2 < 0) {
            return CopyFailResult(fd1, -1, errno);
        }
        struct stat dstInfo;
        if (fstat(fd2, &dstInfo) != 0) {
            return CopyFailResult(fd1, fd2, errno);
        }
        if (!S_ISREG(dstInfo.st_mode)) {
            return CopyFailResult(fd1, fd2, EINVAL);
        }
        if (info.st_dev == dstInfo.st_dev && info.st_ino == dstInfo.st_ino) {
            // Same underlying file (hard link or aliased path): fail before
            // modifying permissions or truncating the source.
            return CopyFailResult(fd1, fd2, EINVAL);
        }
        // Two-phase mode application: converge the destination to the
        // regular permission bits of the source (no set-id bits) BEFORE the
        // truncate and write, so neither the stale content nor the new
        // content is ever exposed under the destination's previous mode;
        // restore the set-id bits AFTER the write — BSD-derived kernels
        // clear them on writes by the owning user, so they can only be
        // applied once the copy is done.
        if (ApplyFileMode(fd2, writeMode) != 0) {
            return CopyFailResult(fd1, fd2, errno);
        }
        if (ftruncate(fd2, 0) != 0) {
            return CopyFailResult(fd1, fd2, errno);
        }
    }

    ssize_t ret = read(fd1, buf, sizeof(buf) - 1);
    while (ret > 0) {
        if (WriteAll(fd2, buf, ret) < 0) {
            return CopyFailResult(fd1, fd2, errno);
        }
        CJStdClear(buf, sizeof(buf));
        ret = read(fd1, buf, sizeof(buf) - 1);
    }

    if (ret < 0) {
        return CopyFailResult(fd1, fd2, errno);
    }

    if (overwritten) {
        if (ApplyFileMode(fd2, mode) != 0) {
            return CopyFailResult(fd1, fd2, errno);
        }
    } else {
        struct stat finalInfo;
        if (fstat(fd2, &finalInfo) == 0) {
            (void)ApplyFileMode(fd2, (finalInfo.st_mode & 07777) | (mode & (S_ISUID | S_ISGID | S_ISVTX)));
        }
    }
    (void)close(fd1);
    (void)close(fd2);
    return GetDefaultResult();
}

extern FsError* CJ_FS_CopyREF(char* dir1, char* dir2)
{
    return CopyFileWithSourceMode(dir1, dir2, true, false);
}

extern FsError* CJ_FS_CopySTREAM(char* dir1, char* dir2)
{
    return CopyFileWithSourceMode(dir1, dir2, true, true);
}

/*
 * File
 */

extern int64_t CJ_FS_GetFileSize(intptr_t fd)
{
    struct stat buf;

    if (fstat((int32_t)fd, &buf) < 0) {
        return -1;
    }
    // Check whether `path` refers to a readable file
    // To utilize "short-circuit evaluation", we list cases heuristically with their usage frequency
    bool readable = S_ISREG(buf.st_mode) || // Regular file
        S_ISBLK(buf.st_mode) ||             // Block device
        S_ISLNK(buf.st_mode) ||             // Symlink
        S_ISCHR(buf.st_mode) ||             // Character device
        S_ISFIFO(buf.st_mode);              // FIFO (named pipe)
    if (!readable) {
        return -1;
    }
    return buf.st_size;
}

extern int64_t CJ_FS_Seek(intptr_t fd, int32_t whence, int64_t offset)
{
    if (!(whence == SEEK_SET || whence == SEEK_CUR || whence == SEEK_END)) {
        return -1;
    }
    off_t res = lseek((int32_t)fd, offset, whence);
    if (res == -1) {
        return -errno;
    }
    return res;
}

static char* CJ_FS_ErrmesGet(int errnoValue)
{
    char* buf = (char*)malloc(BUF_SIZE * sizeof(char));
    if (buf == NULL) {
        return NULL;
    }

    if (strerror_r(errnoValue, buf, BUF_SIZE) != 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

extern int32_t CJ_FS_OpenFileInto(const char* path, int32_t openMode, FsInfo* out)
{
    if (out == NULL) {
        return EINVAL;
    }
    int flags = 0;
    switch (openMode) {
        case CJ_RDONLY:
            flags = O_RDONLY;
            break;
        case CJ_WRONLY:
            flags = O_WRONLY | O_CREAT | O_TRUNC;
            break;
        case CJ_APPEND:
            flags = O_WRONLY | O_CREAT | O_APPEND;
            break;
        case CJ_RDWT:
            flags = O_RDWR | O_CREAT;
            break;
        default:
            break;
    }

    flags |= O_CLOEXEC;
    // Fast path: direct open() with O_NOFOLLOW avoids realpath() syscall walk on normal files.
    int32_t fd = open(path, flags | O_NOFOLLOW, DEFFILEMODE);
    if (fd >= 0) {
        out->fd = (intptr_t)fd;
        out->msg = NULL;
        return 0;
    }

    int savedErrno = errno;
    if (savedErrno == ELOOP) {
        // Final component may be a symlink; resolve via realpath() to preserve exact symlink semantics.
        char realPath[PATH_MAX + 1] = {0x00};
        if (realpath(path, realPath) == NULL) {
            savedErrno = errno;
            if (savedErrno == ENOENT && (flags & O_CREAT)) {
                fd = open(path, flags | O_NOFOLLOW | O_EXCL, DEFFILEMODE);
                if (fd >= 0) {
                    out->fd = (intptr_t)fd;
                    out->msg = NULL;
                    return 0;
                }
                savedErrno = errno;
            }
        } else {
            fd = open(realPath, flags | O_NOFOLLOW, DEFFILEMODE);
            if (fd >= 0) {
                out->fd = (intptr_t)fd;
                out->msg = NULL;
                return 0;
            }
            savedErrno = errno;
        }
    }

    out->fd = -1;
    out->msg = CJ_FS_ErrmesGet(savedErrno);
    return savedErrno;
}

extern FsInfo* CJ_FS_OpenFile(const char* path, int32_t openMode)
{
    FsInfo* result = GetDefaultFsResult();
    if (result == NULL) {
        return NULL;
    }
    (void)CJ_FS_OpenFileInto(path, openMode, result);
    return result;
}

/* If return < 0, close file failed. */
extern int64_t CJ_FS_CloseFile(intptr_t fd)
{
    return (int64_t)close((int32_t)fd);
}

/*
 * If return == 0, read end.
 * If return < 0, read failed.
 */
extern int64_t CJ_FS_FileRead(intptr_t fd, char* buffer, size_t maxLen)
{
    return (int64_t)read((int32_t)fd, (char*)buffer, maxLen);
}

extern bool CJ_FS_FileWrite(intptr_t fd, const char* buffer, size_t maxLen)
{
    const char* ptr = buffer;
    size_t remainingLen = maxLen;
    while (remainingLen > 0) {
        ssize_t writeSize = write((int32_t)fd, (char*)ptr, remainingLen);
        if (writeSize <= 0) {
            break;
        }
        remainingLen -= (size_t)writeSize;
        ptr += writeSize;
    }
    return (int64_t)remainingLen == 0;
}

static FsError* RenameNormalized(const char* sourcePath, const char* destinationPath)
{
    if (rename(sourcePath, destinationPath) == 0) {
        return GetDefaultResult();
    }
    int renameErr = errno;
    if (renameErr != ENOTEMPTY && renameErr != EEXIST && renameErr != EISDIR && renameErr != ENOTDIR) {
        errno = renameErr;
        return GetErrnoResult();
    }

    struct stat srcBuf;
    struct stat dstBuf;
    if (lstat(sourcePath, &srcBuf) != 0 || lstat(destinationPath, &dstBuf) != 0 ||
        srcBuf.st_dev != dstBuf.st_dev) {
        errno = renameErr;
        return GetErrnoResult();
    }

    // Move existing destination to a short sibling backup path in the same parent
    // directory so long basenames never hit ENAMETOOLONG and destinationPath can be
    // restored intact if rename(sourcePath, destinationPath) fails.
    size_t dstLen = strlen(destinationPath);
    while (dstLen > 1 && destinationPath[dstLen - 1] == '/') {
        dstLen--;
    }
    size_t dirPrefixLen = 0;
    for (size_t i = dstLen; i > 0; i--) {
        if (destinationPath[i - 1] == '/') {
            dirPrefixLen = i;
            break;
        }
    }
    size_t backupCap = dirPrefixLen + 64;
    char* backupPath = (char*)malloc(backupCap);
    if (backupPath == NULL) {
        errno = ENOMEM;
        return GetErrnoResult();
    }

    bool movedToBackup = false;
    int backupErr = EEXIST;
    static unsigned int s_renameSeq = 0;
    unsigned int seq = __atomic_fetch_add(&s_renameSeq, 1u, __ATOMIC_RELAXED);
#ifdef __wasi__
    long pidVal = 0L;
#else
    long pidVal = (long)getpid();
#endif
    for (unsigned int attempt = 0; attempt < 64; attempt++) {
        int n = CJStdFormat(backupPath, backupCap, "%.*s.cj_rbak_%ld_%u_%u",
            (int)dirPrefixLen, destinationPath, pidVal, seq, attempt);
        if (n < 0) {
            backupErr = ENAMETOOLONG;
            break;
        }
        struct stat tmpBuf;
        if (lstat(backupPath, &tmpBuf) == 0) {
            continue;
        }
        if (rename(destinationPath, backupPath) == 0) {
            movedToBackup = true;
            break;
        }
        backupErr = errno;
        if (backupErr != EEXIST && backupErr != ENOTEMPTY) {
            break;
        }
    }
    if (!movedToBackup) {
        free(backupPath);
        errno = backupErr;
        return GetErrnoResult();
    }

    if (rename(sourcePath, destinationPath) != 0) {
        int savedErr = errno;
        (void)rename(backupPath, destinationPath);
        free(backupPath);
        errno = savedErr;
        return GetErrnoResult();
    }

    if (S_ISDIR(dstBuf.st_mode)) {
        int rc = RemoveTree(backupPath);
        free(backupPath);
        if (rc != 0) {
            errno = rc;
            return GetErrnoResult();
        }
        return GetDefaultResult();
    }
    if (remove(backupPath) != 0) {
        int savedErr = errno;
        free(backupPath);
        errno = savedErr;
        return GetErrnoResult();
    }
    free(backupPath);
    return GetDefaultResult();
}

extern FsError* CJ_FS_Rename(const char* sourcePath, const char* destinationPath)
{
    // Trailing slashes would make the kernel resolve a symlink in the final component.
    char* srcNorm = NormalizeNoFollowPath(sourcePath);
    char* dstNorm = NormalizeNoFollowPath(destinationPath);
    FsError* result = (srcNorm == NULL || dstNorm == NULL) ? GetErrnoResult() : RenameNormalized(srcNorm, dstNorm);
    free(srcNorm);
    free(dstNorm);
    return result;
}

#ifndef __wasi__
/* Set FD_CLOEXEC on fd, retrying EINTR; returns -1 with errno on failure. */
static int MarkFdCloexec(int fd)
{
    int flags;
    do {
        flags = fcntl(fd, F_GETFD);
    } while (flags < 0 && errno == EINTR);
    if (flags < 0) {
        return -1;
    }
    if (flags & FD_CLOEXEC) {
        return 0;
    }
    do {
        flags = fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    } while (flags < 0 && errno == EINTR);
    return flags;
}

#endif

extern intptr_t CJ_FS_CreateTempFile(char* path)
{
#ifdef __wasi__
    return CreateWasiTemp(path, false);
#else
    int fd = mkstemp(path);
    if (fd < 0) {
        return fd;
    }
    /* No portable C standard defines an mkstemp variant with O_CLOEXEC
     * (glibc/BSD mkostemp is a vendor extension, unavailable on some
     * targets), so mark the descriptor right after creation; the brief
     * window between the two calls cannot be closed portably at C level
     * (Python builds the same semantics from open(2) instead). Fail
     * closed: a temporary file that survives exec would leak to every
     * child (issue 1310). */
    if (MarkFdCloexec(fd) < 0) {
        int savedErrno = errno;
        (void)close(fd);
        (void)unlink(path);
        errno = savedErrno;
        return -1;
    }
    return fd;
#endif
}

/*
 * Util
 */
extern FsError* CJ_FS_Remove(const char* path, bool recursive)
{
    /*
     * Normalize the path first: a trailing '/' or '/.' would make the kernel
     * resolve the final component through a symlink ("link/" is "link/."),
     * defeating the no-follow semantics of the removal below.
     */
    char* normPath = NormalizeNoFollowPath(path);
    if (normPath == NULL) {
        return GetErrnoResult();
    }

    FsError* result = NULL;
    if (recursive) {
        int rc = RemoveTree(normPath);
        if (rc == 0) {
            result = GetDefaultResult();
        } else {
            errno = rc;
            result = GetErrnoResult();
        }
    } else if (remove(normPath) != 0) {
        result = GetErrnoResult();
    } else {
        result = GetDefaultResult();
    }

    free(normPath);
    return result;
}

static FsError* GetErrnoResult(void)
{
    int savedErrno = errno;
    char* errMsg = CJ_FS_ErrmesGet(savedErrno);
    FsError* result = (FsError*)malloc(sizeof(FsError));
    if (result == NULL) {
        free(errMsg);
        return NULL;
    }
    result->rtnCode = -savedErrno;
    result->msg = errMsg;
    return result;
}

static int64_t BuildSubPath(char* dirPath, const int64_t pathLen, const char* subName)
{
    int64_t nameLen = (int64_t)strlen(subName);
    if ((nameLen == 1 && subName[0] == '.') ||
        (nameLen == 2 && subName[0] == '.' && subName[1] == '.')) { // 2 is the size of ".."
        return -1;
    }
    if ((MAX_PATH_LEN - (pathLen + 1)) <= 0 || (MAX_PATH_LEN - (pathLen + 1)) < (nameLen + 1)) {
        return -1;
    }
    if (!CJStdCopy(dirPath + pathLen + 1, (size_t)(MAX_PATH_LEN - (pathLen + 1)), subName, (size_t)nameLen + 1)) {
        return -1;
    }
    return pathLen + nameLen + 1;
}

extern FsError* CJ_FS_Truncate(int32_t fd, int64_t length)
{
    int ret = ftruncate(fd, length);
    if (ret != 0) {
        return GetErrnoResult();
    }
    return GetDefaultResult();
}
