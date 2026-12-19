#include "Heap/z/zInitialize.hpp"
// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

// ZGC os/linux/gc/z/zPhysicalMemoryBacking_linux.cpp:53-707. Differences
// that are HotSpot infrastructure: is_init_completed() (no VM init flag: the hugetlbfs ENOSPC
// retry always runs its three attempts); SafeFetch32 (no signal-handler
// safe fetch: the tmpfs compat touch is a plain volatile read); os::Linux
// NUMA/THP helpers are the underlying syscalls.

#include "RuntimeConfig.h"
#include "Heap/z/zPhysicalMemoryBacking_linux.hpp"

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "Base/Globals.h"
#include "Base/Log.h"
#include "Base/LogFile.h"
#include "Heap/z/zAddress.inline.hpp"
#include "Heap/z/zErrno.hpp"
#include "Heap/z/zGlobals.hpp"
#include "Heap/z/zHeuristics.hpp"
#include "Heap/z/zLargePages.inline.hpp"
#include "Heap/z/zMountPoint_linux.hpp"
#include "Heap/z/zNUMA.inline.hpp"
#include "Heap/z/z_globals.hpp"

namespace MapleRuntime {

//
// Support for building on older Linux systems
//

// memfd_create(2) flags
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC                      0x0001U
#endif
#ifndef MFD_HUGETLB
#define MFD_HUGETLB                      0x0004U
#endif
#ifndef MFD_HUGE_2MB
#define MFD_HUGE_2MB                     0x54000000U
#endif

// open(2) flags
#ifndef O_TMPFILE
#define O_TMPFILE                        (020000000 | O_DIRECTORY)
#endif

// fallocate(2) flags
#ifndef FALLOC_FL_KEEP_SIZE
#define FALLOC_FL_KEEP_SIZE              0x01
#endif
#ifndef FALLOC_FL_PUNCH_HOLE
#define FALLOC_FL_PUNCH_HOLE             0x02
#endif

// Filesystem types, see statfs(2)
#ifndef TMPFS_MAGIC
#define TMPFS_MAGIC                      0x01021994
#endif
#ifndef HUGETLBFS_MAGIC
#define HUGETLBFS_MAGIC                  0x958458f6
#endif

// Filesystem names
#define ZFILESYSTEM_TMPFS                "tmpfs"
#define ZFILESYSTEM_HUGETLBFS            "hugetlbfs"

// Proc file entry for max map mount
#define ZFILENAME_PROC_MAX_MAP_COUNT     "/proc/sys/vm/max_map_count"

// mremap(2) / madvise(2) flags
#ifndef MREMAP_MAYMOVE
#define MREMAP_MAYMOVE                   1
#endif
#ifndef MREMAP_FIXED
#define MREMAP_FIXED                     2
#endif
#ifndef MREMAP_DONTUNMAP
#define MREMAP_DONTUNMAP                 4
#endif
#ifndef MADV_POPULATE_WRITE
#define MADV_POPULATE_WRITE              23
#endif
#ifndef MADV_COLLAPSE
#define MADV_COLLAPSE                    25
#endif

// Sysfs files for transparent huge pages
#define ZFILENAME_THP_ENABLED            "/sys/kernel/mm/transparent_hugepage/enabled"
#define ZFILENAME_SHMEM_ENABLED          "/sys/kernel/mm/transparent_hugepage/shmem_enabled"

// Cangjie heap filename
#define ZFILENAME_HEAP                   "cangjie_heap"

// Preferred tmpfs mount points, ordered by priority
static const char* ZPreferredTmpfsMountpoints[] = {
  "/dev/shm",
  "/run/shm",
  nullptr
};

// Preferred hugetlbfs mount points, ordered by priority
static const char* ZPreferredHugetlbfsMountpoints[] = {
  "/dev/hugepages",
  "/hugepages",
  nullptr
};

static int z_fallocate_hugetlbfs_attempts = 3;
static bool z_fallocate_supported = true;
static std::atomic<bool> z_madv_populate_write_supported{true};
static constexpr size_t thp_threshold = 48 * MB;

static bool z_sysfs_bracket_equals(const char* path, const char* token1, const char* token2) {
  FILE* const file = fopen(path, "r");
  if (file == nullptr) {
    return false;
  }
  char line[256];
  bool matched = false;
  if (fgets(line, sizeof(line), file) != nullptr) {
    const char* const open = strchr(line, '[');
    const char* const close = open != nullptr ? strchr(open, ']') : nullptr;
    if (open != nullptr && close != nullptr) {
      const size_t len = static_cast<size_t>(close - open - 1);
      matched = (token1 != nullptr && strlen(token1) == len && strncmp(open + 1, token1, len) == 0) ||
                (token2 != nullptr && strlen(token2) == len && strncmp(open + 1, token2, len) == 0);
    }
  }
  fclose(file);
  return matched;
}

static bool z_anon_thp_available() {
  return z_sysfs_bracket_equals(ZFILENAME_THP_ENABLED, "madvise", "always");
}

static bool z_shmem_thp_disabled() {
  return z_sysfs_bracket_equals(ZFILENAME_SHMEM_ENABLED, "never", "deny");
}

static bool z_env_flag_true(const char* name) {
  const char* const value = GetRuntimeConfigValue(name);
  return value != nullptr && strcmp(value, "1") == 0;
}

static bool z_env_flag_false(const char* name) {
  const char* const value = GetRuntimeConfigValue(name);
  return value != nullptr && (strcmp(value, "0") == 0 || strcmp(value, "false") == 0);
}

static bool z_should_use_anon_backing() {
  if (ZLargePages::is_explicit() || z_env_flag_true("cjUseLargePages")) {
    return false;
  }
  const char* const backing = GetRuntimeConfigValue("cjHeapBacking");
  if (backing != nullptr) {
    if (strcmp(backing, "memfd") == 0) {
      return false;
    }
    if (strcmp(backing, "anon") == 0) {
      return true;
    }
  }
  if (GetRuntimeConfigValue("cjAllocateHeapAt") != nullptr) {
    return false;
  }
  return z_anon_thp_available() && z_shmem_thp_disabled();
}

// Move exactly one ZGranuleSize granule. MREMAP_DONTUNMAP keeps a (fresh,
// empty) mapping at src, so the source VA is never left unmapped and cannot be
// claimed by an unrelated mmap(2) before the PROT_NONE placeholder is restored.
// A single granule always lies within a single VMA, so the cross-VMA EFAULT of
// a multi-granule mremap(2) cannot occur.
static bool z_mremap_granule(uintptr_t src, uintptr_t dst) {
  return mremap(reinterpret_cast<void*>(src), ZGranuleSize, ZGranuleSize,
                MREMAP_MAYMOVE | MREMAP_FIXED | MREMAP_DONTUNMAP, reinterpret_cast<void*>(dst)) != MAP_FAILED;
}

// Init-time probe (run once, before the anonymous backing is selected): let the
// kernel pick the destination of one granule of a private 2-granule mapping with
// MREMAP_MAYMOVE|MREMAP_DONTUNMAP (no MREMAP_FIXED). No caller-chosen target VA
// exists, so a failure can never have torn down, and nothing here ever unmaps,
// a VMA the probe did not create itself. Any failure (EINVAL on < 5.7, ENOSYS,
// ENOMEM, ...) selects memfd backing; there is no runtime fallback to a
// non-DONTUNMAP mremap(2).
static bool z_mremap_dontunmap_probe() {
  void* const src = mmap(nullptr, 2 * ZGranuleSize, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (src == MAP_FAILED) {
    return false;
  }
  *static_cast<volatile char*>(src) = 0x5a;
  // mremap(2) is variadic and new_address is read whenever MREMAP_DONTUNMAP is
  // set, even without MREMAP_FIXED. Newer kernels reject a non-page-aligned
  // new_address with EINVAL, so pass an explicit null hint instead of leaving
  // the fifth argument as whatever happens to be in the register.
  void* const moved = mremap(src, ZGranuleSize, ZGranuleSize, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, nullptr);
  if (moved == MAP_FAILED) {
    (void)munmap(src, 2 * ZGranuleSize);
    return false;
  }
  const bool ok = *static_cast<volatile char*>(moved) == 0x5a && *static_cast<volatile char*>(src) == 0;
  (void)munmap(moved, ZGranuleSize);
  (void)munmap(src, 2 * ZGranuleSize);
  return ok;
}

// Move [src, src+size) to [dst, dst+size) one granule at a time. A failed
// mremap(MREMAP_FIXED) may already have torn down the dst reservation (Linux
// mremap_to() unmaps the fixed target before its remaining checks), so no
// user-space re-reservation or reverse move can be atomic. Match ZGC
// zPhysicalMemoryBacking_linux.cpp:698 (map failure is fatal): abort
// immediately, before any other thread can observe a lost reservation or a
// partially moved physical segment.
static void z_mremap_move_range(uintptr_t src, uintptr_t dst, size_t size) {
  for (size_t off = 0; off < size; off += ZGranuleSize) {
    if (!z_mremap_granule(src + off, dst + off)) {
      ZErrno err;
      LOG(RTLOG_FATAL, "Failed to remap anonymous backing granule (%s)", err.to_string());
      std::abort();
    }
  }
}

// Cached single probe outcome, shared with ZLargePages::pd_initialize()
// (zLargePages_linux.cpp) so the large-page mode and the selected backing can
// never disagree: if the probe fails, both take the memfd path.
bool z_mremap_dontunmap_available();
bool z_mremap_dontunmap_available() {
  static const bool available = z_mremap_dontunmap_probe();
  return available;
}

static bool z_anon_backing_selected() {
  if (!z_should_use_anon_backing()) {
    return false;
  }
  if (!z_mremap_dontunmap_available()) {
    VLOG(REPORT, "Heap Backing: MREMAP_DONTUNMAP unsupported, using memfd backing");
    return false;
  }
  return true;
}

static int z_memfd_create(const char* name, unsigned int flags) {
  return static_cast<int>(syscall(SYS_memfd_create, name, flags));
}

static int z_fallocate(int fd, int mode, size_t offset, size_t length) {
  return static_cast<int>(syscall(SYS_fallocate, fd, mode, static_cast<off_t>(offset), static_cast<off_t>(length)));
}

ZPhysicalMemoryBacking::ZPhysicalMemoryBacking(size_t max_capacity)
  : _fd(-1),
    _anon_base(0),
    _size(0),
    _filesystem(0),
    _block_size(0),
    _available(0),
    _use_anon(false),
    _anon_thp(false),
    _initialized(false),
    _anon_committed(0) {
  if (z_anon_backing_selected()) {
    _use_anon = true;
    _anon_thp = !z_env_flag_false("cjUseTransparentHugePages") && z_anon_thp_available();
    _block_size = ZGranuleSize;
    if (max_capacity == 0) {
      _size = 0;
      _initialized = true;
      return;
    }
    const size_t reserve_size = max_capacity + ZGranuleSize;
    void* const raw = mmap(nullptr, reserve_size, PROT_NONE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) {
      ZErrno err;
      ZInitialize::error("Failed to reserve anonymous backing address space (%s)", err.to_string());
      return;
    }
    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned_addr = AlignUp(raw_addr, ZGranuleSize);
    const size_t prefix = aligned_addr - raw_addr;
    const size_t suffix = reserve_size - prefix - max_capacity;
    if (prefix > 0) {
      (void)munmap(reinterpret_cast<void*>(raw_addr), prefix);
    }
    if (suffix > 0) {
      (void)munmap(reinterpret_cast<void*>(aligned_addr + max_capacity), suffix);
    }
    _anon_base = aligned_addr;
    _size = max_capacity;
    _initialized = true;
    VLOG(REPORT, "Heap Backing: anonymous (THP=%s, capacity=%zuM)",
         _anon_thp ? "enabled" : "disabled", max_capacity / MB);
    return;
  }

  // Create backing file
  _fd = create_fd(ZFILENAME_HEAP);
  if (_fd == -1) {
    ZInitialize::error("Failed to create heap backing file");
    return;
  }

  // Truncate backing file
  while (ftruncate(_fd, static_cast<off_t>(max_capacity)) == -1) {
    if (errno != EINTR) {
      ZErrno err;
      ZInitialize::error("Failed to truncate backing file (%s)", err.to_string());
      return;
    }
  }

  _size = max_capacity;

  // Get filesystem statistics
  struct statfs buf;
  if (fstatfs(_fd, &buf) == -1) {
    ZErrno err;
    ZInitialize::error("Failed to determine filesystem type for backing file (%s)", err.to_string());
    return;
  }

  _filesystem = static_cast<uint64_t>(buf.f_type);
  _block_size = static_cast<size_t>(buf.f_bsize);
  _available = static_cast<size_t>(buf.f_bavail) * _block_size;

  VLOG(REPORT, "Heap Backing Filesystem: %s (0x%llx)",
       is_tmpfs() ? ZFILESYSTEM_TMPFS : is_hugetlbfs() ? ZFILESYSTEM_HUGETLBFS : "other",
       static_cast<unsigned long long>(_filesystem));

  // Make sure the filesystem type matches requested large page type
  if (ZLargePages::is_transparent() && !is_tmpfs()) {
    ZInitialize::error("cjUseTransparentHugePages can only be enabled when using a %s filesystem",
        ZFILESYSTEM_TMPFS);
    return;
  }

  if (ZLargePages::is_transparent() && !tmpfs_supports_transparent_huge_pages()) {
    ZInitialize::error("cjUseTransparentHugePages on a %s filesystem not supported by kernel",
        ZFILESYSTEM_TMPFS);
    return;
  }

  if (ZLargePages::is_explicit() && !is_hugetlbfs()) {
    ZInitialize::error("cjUseLargePages (without cjUseTransparentHugePages) can only be enabled "
        "when using a %s filesystem", ZFILESYSTEM_HUGETLBFS);
    return;
  }

  if (!ZLargePages::is_explicit() && is_hugetlbfs()) {
    ZInitialize::error("cjUseLargePages must be enabled when using a %s filesystem",
        ZFILESYSTEM_HUGETLBFS);
    return;
  }

  // Make sure the filesystem block size is compatible
  if (ZGranuleSize % _block_size != 0) {
    ZInitialize::error("Filesystem backing the heap has incompatible block size (%zu)",
        _block_size);
    return;
  }

  if (is_hugetlbfs() && _block_size != ZGranuleSize) {
    ZInitialize::error("%s filesystem has unexpected block size %zu (expected %zu)",
        ZFILESYSTEM_HUGETLBFS, _block_size, ZGranuleSize);
    return;
  }

  // Successfully initialized
  _initialized = true;
}

ZPhysicalMemoryBacking::~ZPhysicalMemoryBacking() {
  // ZGC keeps the backing file for the whole VM lifetime; gtests here build
  // and tear down backings, so release the descriptor and anonymous reserve.
  if (_anon_base != 0 && _size > 0) {
    (void)munmap(reinterpret_cast<void*>(_anon_base), _size);
    _anon_base = 0;
  }
  if (_fd != -1) {
    close(_fd);
    _fd = -1;
  }
}

int ZPhysicalMemoryBacking::create_mem_fd(const char* name) const {
  assert(ZGranuleSize == 2 * MB);

  // Create file name
  char filename[PATH_MAX];
  snprintf(filename, sizeof(filename), "%s%s", name, ZLargePages::is_explicit() ? ".hugetlb" : "");

  // Create file
  const unsigned int extra_flags = ZLargePages::is_explicit() ? (MFD_HUGETLB | MFD_HUGE_2MB) : 0;
  const int fd = z_memfd_create(filename, MFD_CLOEXEC | extra_flags);
  if (fd == -1) {
    ZErrno err;
    DLOG(REPORT, "Failed to create memfd file (%s)",
         (ZLargePages::is_explicit() && (err == EINVAL || err == ENODEV)) ?
         "Hugepages (2M) not available" : err.to_string());
    return -1;
  }

  VLOG(REPORT, "Heap Backing File: /memfd:%s", filename);

  return fd;
}

int ZPhysicalMemoryBacking::create_file_fd(const char* name) const {
  const char* const filesystem = ZLargePages::is_explicit()
                                 ? ZFILESYSTEM_HUGETLBFS
                                 : ZFILESYSTEM_TMPFS;
  const char** const preferred_mountpoints = ZLargePages::is_explicit()
                                             ? ZPreferredHugetlbfsMountpoints
                                             : ZPreferredTmpfsMountpoints;

  // Find mountpoint
  ZMountPoint mountpoint(filesystem, preferred_mountpoints);
  if (mountpoint.get() == nullptr) {
    LOG(RTLOG_ERROR, "Use cjAllocateHeapAt to specify the path to a %s filesystem", filesystem);
    return -1;
  }

  // Try to create an anonymous file using the O_TMPFILE flag. Note that this
  // flag requires kernel >= 3.11. If this fails we fall back to open/unlink.
  const int fd_anon = open(mountpoint.get(), O_TMPFILE|O_EXCL|O_RDWR|O_CLOEXEC, S_IRUSR|S_IWUSR);
  if (fd_anon == -1) {
    ZErrno err;
    DLOG(REPORT, "Failed to create anonymous file in %s (%s)", mountpoint.get(),
         (err == EINVAL ? "Not supported" : err.to_string()));
  } else {
    // Get inode number for anonymous file
    struct stat stat_buf;
    if (fstat(fd_anon, &stat_buf) == -1) {
      ZErrno err;
      LOG(RTLOG_ERROR, "Failed to determine inode number for anonymous file (%s)", err.to_string());
      return -1;
    }

    VLOG(REPORT, "Heap Backing File: %s/#%llu", mountpoint.get(), static_cast<unsigned long long>(stat_buf.st_ino));

    return fd_anon;
  }

  DLOG(REPORT, "Falling back to open/unlink");

  // Create file name
  char filename[PATH_MAX];
  snprintf(filename, sizeof(filename), "%s/%s.%d", mountpoint.get(), name, static_cast<int>(getpid()));

  // Create file
  const int fd = open(filename, O_CREAT|O_EXCL|O_RDWR|O_CLOEXEC, S_IRUSR|S_IWUSR);
  if (fd == -1) {
    ZErrno err;
    LOG(RTLOG_ERROR, "Failed to create file %s (%s)", filename, err.to_string());
    return -1;
  }

  // Unlink file
  if (unlink(filename) == -1) {
    ZErrno err;
    LOG(RTLOG_ERROR, "Failed to unlink file %s (%s)", filename, err.to_string());
    return -1;
  }

  VLOG(REPORT, "Heap Backing File: %s", filename);

  return fd;
}

int ZPhysicalMemoryBacking::create_fd(const char* name) const {
  if (GetRuntimeConfigValue("cjAllocateHeapAt") == nullptr) {
    // If the path is not explicitly specified, then we first try to create a memfd file
    // instead of looking for a tmpfd/hugetlbfs mount point. Note that memfd_create() might
    // not be supported at all (requires kernel >= 3.17), or it might not support large
    // pages (requires kernel >= 4.14). If memfd_create() fails, then we try to create a
    // file on an accessible tmpfs or hugetlbfs mount point.
    const int fd = create_mem_fd(name);
    if (fd != -1) {
      return fd;
    }

    DLOG(REPORT, "Falling back to searching for an accessible mount point");
  }

  return create_file_fd(name);
}

bool ZPhysicalMemoryBacking::is_initialized() const {
  return _initialized;
}

void ZPhysicalMemoryBacking::warn_available_space(size_t max_capacity) const {
  // Note that the available space on a tmpfs or a hugetlbfs filesystem
  // will be zero if no size limit was specified when it was mounted.
  if (_available == 0) {
    // No size limit set, skip check
    VLOG(REPORT, "Available space on backing filesystem: N/A");
    return;
  }

  VLOG(REPORT, "Available space on backing filesystem: %zuM", _available / MB);

  // Warn if the filesystem doesn't currently have enough space available to hold
  // the max heap size. The max heap size will be capped if we later hit this limit
  // when trying to expand the heap.
  if (_available < max_capacity) {
    LOG(RTLOG_WARNING, "***** WARNING! INCORRECT SYSTEM CONFIGURATION DETECTED! *****");
    LOG(RTLOG_WARNING, "Not enough space available on the backing filesystem to hold the current max Cangjie heap");
    LOG(RTLOG_WARNING, "size (%zuM). Please adjust the size of the backing filesystem accordingly "
        "(available", max_capacity / MB);
    LOG(RTLOG_WARNING, "space is currently %zuM). Continuing execution with the current filesystem "
        "size could", _available / MB);
    LOG(RTLOG_WARNING, "lead to a premature OutOfMemoryError being thrown, due to failure to commit memory.");
  }
}

void ZPhysicalMemoryBacking::warn_max_map_count(size_t max_capacity) const {
  const char* const filename = ZFILENAME_PROC_MAX_MAP_COUNT;
  FILE* const file = fopen(filename, "r");
  if (file == nullptr) {
    // Failed to open file, skip check
    DLOG(REPORT, "Failed to open %s", filename);
    return;
  }

  size_t actual_max_map_count = 0;
  const int result = fscanf(file, "%zu", &actual_max_map_count);
  fclose(file);
  if (result != 1) {
    // Failed to read file, skip check
    DLOG(REPORT, "Failed to read %s", filename);
    return;
  }

  // The required max map count is impossible to calculate exactly since subsystems
  // other than ZGC are also creating memory mappings, and we have no control over that.
  // However, ZGC tends to create the most mappings and dominate the total count.
  // In the worst cases, ZGC will map each granule three times, i.e. once per heap view.
  // We speculate that we need another 20% to allow for non-ZGC subsystems to map memory.
  const size_t required_max_map_count = static_cast<size_t>(((max_capacity >> ZGranuleSizeShift)) * 3 * 1.2);
  if (actual_max_map_count < required_max_map_count) {
    LOG(RTLOG_WARNING, "***** WARNING! INCORRECT SYSTEM CONFIGURATION DETECTED! *****");
    LOG(RTLOG_WARNING, "The system limit on number of memory mappings per process might be too low for the given");
    LOG(RTLOG_WARNING, "max Cangjie heap size (%zuM). Please adjust %s to allow for at",
        max_capacity / MB, filename);
    LOG(RTLOG_WARNING, "least %zu mappings (current limit is %zu). Continuing execution "
        "with the current", required_max_map_count, actual_max_map_count);
    LOG(RTLOG_WARNING, "limit could lead to a premature OutOfMemoryError being thrown, due to failure to map memory.");
  }
}

void ZPhysicalMemoryBacking::warn_commit_limits(size_t max_capacity) const {
  // Warn if available space is too low
  if (!_use_anon) {
    warn_available_space(max_capacity);
  }

  // Warn if max map count is too low
  warn_max_map_count(max_capacity);
}

bool ZPhysicalMemoryBacking::is_tmpfs() const {
  return _filesystem == TMPFS_MAGIC;
}

bool ZPhysicalMemoryBacking::is_hugetlbfs() const {
  return _filesystem == HUGETLBFS_MAGIC;
}

bool ZPhysicalMemoryBacking::tmpfs_supports_transparent_huge_pages() const {
  // If the shmem_enabled file exists and is readable then we
  // know the kernel supports transparent huge pages for tmpfs.
  return access(ZFILENAME_SHMEM_ENABLED, R_OK) == 0;
}

static void pretouch_memory(char* start, char* end, size_t page_size) {
  for (char* p = start; p < end; p += page_size) {
    volatile char* const vp = p;
    *vp = *vp;
  }
}

ZErrno ZPhysicalMemoryBacking::fallocate_compat_mmap_hugetlbfs(zbacking_offset offset, size_t length, bool touch) const {
  // On hugetlbfs, mapping a file segment will fail immediately, without
  // the need to touch the mapped pages first, if there aren't enough huge
  // pages available to back the mapping.
  void* const addr = mmap(nullptr, length, PROT_READ|PROT_WRITE, MAP_SHARED, _fd, static_cast<off_t>(untype(offset)));
  if (addr == MAP_FAILED) {
    // Failed
    return errno;
  }

  // Once mapped, the huge pages are only reserved. We need to touch them
  // to associate them with the file segment. Note that we can not punch
  // hole in file segments which only have reserved pages.
  if (touch) {
    char* const start = (char*)addr;
    char* const end = start + length;
    pretouch_memory(start, end, _block_size);
  }

  // Unmap again. From now on, the huge pages that were mapped are allocated
  // to this file. There's no risk of getting a SIGBUS when mapping and
  // touching these pages again.
  if (munmap(addr, length) == -1) {
    // Failed
    return errno;
  }

  // Success
  return 0;
}

static bool safe_touch_mapping(void* addr, size_t length, size_t page_size) {
  char* const start = (char*)addr;
  char* const end = start + length;

  // HotSpot uses SafeFetch32 to survive a SIGBUS here. Without a
  // signal-handler based safe fetch a failed backing allocation on tmpfs
  // (fallocate(2) unsupported, kernel < 3.5) terminates the process.
  for (char *p = start; p < end; p += page_size) {
    volatile int* const vp = reinterpret_cast<volatile int*>(p);
    (void)*vp;
  }

  // Success
  return true;
}

ZErrno ZPhysicalMemoryBacking::fallocate_compat_mmap_tmpfs(zbacking_offset offset, size_t length) const {
  // On tmpfs, we need to touch the mapped pages to figure out
  // if there are enough pages available to back the mapping.
  void* const addr = mmap(nullptr, length, PROT_READ|PROT_WRITE, MAP_SHARED, _fd, static_cast<off_t>(untype(offset)));
  if (addr == MAP_FAILED) {
    // Failed
    return errno;
  }

  // Maybe madvise the mapping to use transparent huge pages
  if (ZLargePages::is_transparent()) {
    (void)madvise(addr, length, MADV_HUGEPAGE);
  }

  // Touch the mapping (safely) to make sure it's backed by memory
  const bool backed = safe_touch_mapping(addr, length, _block_size);

  // Unmap again. If successfully touched, the backing memory will
  // be allocated to this file. There's no risk of getting a SIGBUS
  // when mapping and touching these pages again.
  if (munmap(addr, length) == -1) {
    // Failed
    return errno;
  }

  // Success
  return backed ? 0 : ENOMEM;
}

ZErrno ZPhysicalMemoryBacking::fallocate_compat_pwrite(zbacking_offset offset, size_t length) const {
  uint8_t data = 0;

  // Allocate backing memory by writing to each block
  for (zbacking_offset pos = offset; pos < offset + length; pos += _block_size) {
    if (pwrite(_fd, &data, sizeof(data), static_cast<off_t>(untype(pos))) == -1) {
      // Failed
      return errno;
    }
  }

  // Success
  return 0;
}

ZErrno ZPhysicalMemoryBacking::fallocate_fill_hole_compat(zbacking_offset offset, size_t length) const {
  // fallocate(2) is only supported by tmpfs since Linux 3.5, and by hugetlbfs
  // since Linux 4.3. When fallocate(2) is not supported we emulate it using
  // mmap/munmap (for hugetlbfs and tmpfs with transparent huge pages) or pwrite
  // (for tmpfs without transparent huge pages and other filesystem types).
  if (ZLargePages::is_explicit()) {
    return fallocate_compat_mmap_hugetlbfs(offset, length, false /* touch */);
  } else if (ZLargePages::is_transparent()) {
    return fallocate_compat_mmap_tmpfs(offset, length);
  } else {
    return fallocate_compat_pwrite(offset, length);
  }
}

ZErrno ZPhysicalMemoryBacking::fallocate_fill_hole_syscall(zbacking_offset offset, size_t length) const {
  const int mode = 0; // Allocate
  const int res = z_fallocate(_fd, mode, untype(offset), length);
  if (res == -1) {
    // Failed
    return errno;
  }

  // Success
  return 0;
}

ZErrno ZPhysicalMemoryBacking::fallocate_fill_hole(zbacking_offset offset, size_t length) const {
  // Using compat mode is more efficient when allocating space on hugetlbfs.
  // Note that allocating huge pages this way will only reserve them, and not
  // associate them with segments of the file. We must guarantee that we at
  // some point touch these segments, otherwise we can not punch hole in them.
  // Also note that we need to use compat mode when using transparent huge pages,
  // since we need to use madvise(2) on the mapping before the page is allocated.
  if (z_fallocate_supported && !ZLargePages::is_enabled()) {
     const ZErrno err = fallocate_fill_hole_syscall(offset, length);
     if (!err) {
       // Success
       return 0;
     }

     if (err != ENOSYS && err != EOPNOTSUPP) {
       // Failed
       return err;
     }

     // Not supported
     DLOG(REPORT, "Falling back to fallocate() compatibility mode");
     z_fallocate_supported = false;
  }

  return fallocate_fill_hole_compat(offset, length);
}

ZErrno ZPhysicalMemoryBacking::fallocate_punch_hole(zbacking_offset offset, size_t length) const {
  if (ZLargePages::is_explicit()) {
    // We can only punch hole in pages that have been touched. Non-touched
    // pages are only reserved, and not associated with any specific file
    // segment. We don't know which pages have been previously touched, so
    // we always touch them here to guarantee that we can punch hole.
    const ZErrno err = fallocate_compat_mmap_hugetlbfs(offset, length, true /* touch */);
    if (err) {
      // Failed
      return err;
    }
  }

  const int mode = FALLOC_FL_PUNCH_HOLE|FALLOC_FL_KEEP_SIZE;
  if (z_fallocate(_fd, mode, untype(offset), length) == -1) {
    // Failed
    return errno;
  }

  // Success
  return 0;
}

ZErrno ZPhysicalMemoryBacking::split_and_fallocate(bool punch_hole, zbacking_offset offset, size_t length) const {
  // Try first half
  const zbacking_offset offset0 = offset;
  const size_t length0 = AlignUp(length / 2, _block_size);
  const ZErrno err0 = fallocate(punch_hole, offset0, length0);
  if (err0) {
    return err0;
  }

  // Try second half
  const zbacking_offset offset1 = offset0 + length0;
  const size_t length1 = length - length0;
  const ZErrno err1 = fallocate(punch_hole, offset1, length1);
  if (err1) {
    return err1;
  }

  // Success
  return 0;
}

ZErrno ZPhysicalMemoryBacking::fallocate(bool punch_hole, zbacking_offset offset, size_t length) const {
  assert(untype(offset) % _block_size == 0);
  assert(length % _block_size == 0);

  const ZErrno err = punch_hole ? fallocate_punch_hole(offset, length) : fallocate_fill_hole(offset, length);
  if (err == EINTR && length > _block_size) {
    // Calling fallocate(2) with a large length can take a long time to
    // complete. When running profilers, such as VTune, this syscall will
    // be constantly interrupted by signals. Expanding the file in smaller
    // steps avoids this problem.
    return split_and_fallocate(punch_hole, offset, length);
  }

  return err;
}

bool ZPhysicalMemoryBacking::commit_inner(zbacking_offset offset, size_t length) const {
  DLOG(ALLOC, "Committing memory: %zuM-%zuM (%zuM)",
       untype(offset) / MB, untype(to_zbacking_offset_end(offset, length)) / MB, length / MB);

  if (_use_anon) {
    assert(untype(offset) % ZGranuleSize == 0);
    assert(length % ZGranuleSize == 0);
    assert(untype(offset) + length <= _size);
    void* const target = reinterpret_cast<void*>(_anon_base + untype(offset));
    // The range is part of the PROT_NONE _anon_base reservation (or a granule
    // left RW by a prior MADV_DONTNEED uncommit). mprotect(2) only changes the
    // protection of the existing VMA; unlike mmap(MAP_FIXED) it never unmaps the
    // reservation first, so a failure (ENOMEM: vm.max_map_count, RLIMIT_DATA,
    // overcommit) leaves the VA owned by the runtime and commit_default() simply
    // retries a smaller prefix (cf. ZGC zPhysicalMemoryBacking_linux.cpp:574).
    if (mprotect(target, length, PROT_READ | PROT_WRITE) != 0) {
      ZErrno err;
      LOG(RTLOG_ERROR, "Failed to commit anonymous backing memory (%s)", err.to_string());
      (void)mprotect(target, length, PROT_NONE); // best effort: undo a partial change
      return false;
    }
    // Priming and reserve refills can commit several granules together.
    // Defer THP for sparse shards only once the allocator assigns a small page.
    const size_t committed_after = _anon_committed.fetch_add(length, std::memory_order_relaxed) + length;
    const bool small_heap = _size < thp_threshold || (ZHeuristics::use_dynamic_soft_max() &&
        committed_after <= thp_threshold && SoftMaxHeapSize.load(std::memory_order_relaxed) < thp_threshold);
    const bool force_thp = z_env_flag_true("cjUseTransparentHugePages");
    const bool use_thp = _anon_thp && (force_thp || !small_heap);
    if (use_thp) {
      (void)madvise(target, length, MADV_HUGEPAGE);
    } else if (madvise(target, length, MADV_NOHUGEPAGE) != 0 && errno != EINVAL) {
      // EINVAL: kernel built without THP, so nothing can be promoted. Any other
      // error leaves THP=always free to inflate the granule: fail this commit.
      ZErrno err;
      LOG(RTLOG_ERROR, "Failed to pin anonymous backing memory to small pages (%s)", err.to_string());
      _anon_committed.fetch_sub(length, std::memory_order_relaxed);
      (void)mprotect(target, length, PROT_NONE); // best effort; the VMA stays reserved
      return false;
    }
    return true;
  }

retry:
  const ZErrno err = fallocate(false /* punch_hole */, offset, length);
  if (err) {
    if (err == ENOSPC && ZLargePages::is_explicit() && z_fallocate_hugetlbfs_attempts-- > 0) {
      // If we fail to allocate during initialization, due to lack of space on
      // the hugetlbfs filesystem, then we wait and retry a few times before
      // giving up. Otherwise there is a risk that running JVMs back-to-back
      // will fail, since there is a delay between process termination and the
      // huge pages owned by that process being returned to the huge page pool
      // and made available for new allocations.
      DLOG(REPORT, "Failed to commit memory (%s), retrying", err.to_string());

      // Wait and retry in one second, in the hope that huge pages will be
      // available by then.
      sleep(1);
      goto retry;
    }

    // Failed
    LOG(RTLOG_ERROR, "Failed to commit memory (%s)", err.to_string());
    return false;
  }

  // Success
  return true;
}

size_t ZPhysicalMemoryBacking::commit_numa_preferred(zbacking_offset offset, size_t length, uint32_t numa_id) const {
  // Setup NUMA policy to allocate memory from a preferred node
  // (os::Linux::numa_set_preferred → set_mempolicy(MPOL_PREFERRED)). The
  // numa_id → node mapping is the sealed topology until A03n (ZNUMA::numa_id_to_node).
  constexpr int kMpolPreferred = 1;
  constexpr unsigned long kMaxNumaNodes = sizeof(unsigned long) * 8;
  const uint32_t node = NumaTopology::SealProcessTopology().NodeAt(numa_id);
  unsigned long mask = node < kMaxNumaNodes ? (1UL << node) : 0UL;
  if (_use_anon) {
    const size_t committed = commit_default(offset, length);
#if defined(SYS_mbind)
    if (committed > 0 && mask != 0UL) {
      void* const target = reinterpret_cast<void*>(_anon_base + untype(offset));
      if (syscall(SYS_mbind, target, committed, kMpolPreferred, &mask, kMaxNumaNodes, 0UL) != 0) {
        LOG(RTLOG_WARNING, "backing NUMA mbind failed: %d", errno);
      }
    }
#endif
    return committed;
  }
  if (syscall(SYS_set_mempolicy, kMpolPreferred, &mask, kMaxNumaNodes) != 0) {
    LOG(RTLOG_WARNING, "backing NUMA preference failed: %d", errno);
  }

  const size_t committed = commit_default(offset, length);

  // Restore NUMA policy
  if (syscall(SYS_set_mempolicy, kMpolPreferred, nullptr, 0UL) != 0) {
    LOG(RTLOG_WARNING, "backing NUMA preference reset failed: %d", errno);
  }

  return committed;
}

size_t ZPhysicalMemoryBacking::commit_default(zbacking_offset offset, size_t length) const {
  // Try to commit the whole region
  if (commit_inner(offset, length)) {
    // Success
    return length;
  }

  // Failed, try to commit as much as possible
  zbacking_offset start = offset;
  zbacking_offset_end end = to_zbacking_offset_end(offset, length);

  for (;;) {
    length = AlignDown((end - start) / 2, ZGranuleSize);
    if (length < ZGranuleSize) {
      // Done, don't commit more
      return start - offset;
    }

    if (commit_inner(start, length)) {
      // Success, try commit more
      start += length;
    } else {
      // Failed, try commit less
      end -= length;
    }
  }
}

size_t ZPhysicalMemoryBacking::commit(zbacking_offset offset, size_t length, uint32_t numa_id) const {
  if (NumaTopology::SealProcessTopology().Count() > 1 && !ZLargePages::is_explicit()) {
    // The memory is required to be preferred at the time it is paged in. As a
    // consequence we must prefer the memory when committing non-large pages.
    return commit_numa_preferred(offset, length, numa_id);
  }

  return commit_default(offset, length);
}

size_t ZPhysicalMemoryBacking::uncommit(zbacking_offset offset, size_t length) const {
  DLOG(ALLOC, "Uncommitting memory: %zuM-%zuM (%zuM)",
       untype(offset) / MB, untype(to_zbacking_offset_end(offset, length)) / MB, length / MB);

  if (_use_anon) {
    assert(untype(offset) % ZGranuleSize == 0);
    assert(length % ZGranuleSize == 0);
    assert(untype(offset) + length <= _size);
    // MADV_DONTNEED on the private anonymous backing frees its 4 KiB and THP
    // pages synchronously without replacing or splitting the VMA, so a failed
    // granule keeps its mapping and contents intact and the returned prefix is
    // exactly what was released (cf. ZGC zPhysicalMemoryBacking_linux.cpp:574).
    size_t released = 0;
    while (released < length) {
      void* const target = reinterpret_cast<void*>(_anon_base + untype(offset) + released);
      if (madvise(target, ZGranuleSize, MADV_DONTNEED) != 0) {
        ZErrno err;
        LOG(RTLOG_ERROR, "Failed to uncommit anonymous backing memory (%s)", err.to_string());
        break;
      }
      released += ZGranuleSize;
    }
    _anon_committed.fetch_sub(released, std::memory_order_relaxed);
    return released;
  }

  const ZErrno err = fallocate(true /* punch_hole */, offset, length);
  if (err) {
    LOG(RTLOG_ERROR, "Failed to uncommit memory (%s)", err.to_string());
    return 0;
  }

  return length;
}

bool ZPhysicalMemoryBacking::defer_startup_thp(uintptr_t base, bool first) const {
  // The ready reserve can push committed bytes past the THP threshold
  // without a single full Eden shard. Use actual shard demand here.
  if (!_anon_thp || _dense_eden.load(std::memory_order_relaxed) || _size < thp_threshold ||
      z_env_flag_true("cjUseTransparentHugePages")) {
    return false;
  }
  if (!ZHeuristics::use_dynamic_soft_max()) {
    if (!first) {
      return false;
    }
  } else {
    const size_t soft = SoftMaxHeapSize.load(std::memory_order_relaxed);
    if (soft < thp_threshold || (!first && soft > 64 * MB)) {
      return false;
    }
  }
  return madvise(reinterpret_cast<void*>(base), ZGranuleSize, MADV_NOHUGEPAGE) == 0;
}

bool ZPhysicalMemoryBacking::promote_startup_page(uintptr_t base, bool collapse) const {
  void* const page = reinterpret_cast<void*>(base);
  if (madvise(page, ZGranuleSize, MADV_HUGEPAGE) != 0) {
    return false;
  }
  // The first writes already installed base pages. Collapse is best effort
  // (older kernels return EINVAL) and preserves concurrently written bytes.
  if (collapse) {
    (void)madvise(page, ZGranuleSize, MADV_COLLAPSE);
  }
  return true;
}

void ZPhysicalMemoryBacking::map(zaddress_unsafe addr, size_t size, zbacking_offset offset) const {
  if (_use_anon) {
    assert(untype(addr) % ZGranuleSize == 0);
    assert(untype(offset) % ZGranuleSize == 0);
    assert(size % ZGranuleSize == 0);
    assert(untype(offset) + size <= _size);
    const uintptr_t src = _anon_base + untype(offset);
    const uintptr_t dst = untype(addr);
    z_mremap_move_range(src, dst, size);
    const void* const placeholder = mmap(reinterpret_cast<void*>(src), size, PROT_NONE,
                                         MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    if (placeholder == MAP_FAILED) {
      ZErrno err;
      LOG(RTLOG_FATAL, "Failed to restore anonymous backing placeholder (%s)", err.to_string());
    }
    return;
  }
  const void* const res = mmap((void*)untype(addr), size, PROT_READ|PROT_WRITE, MAP_FIXED|MAP_SHARED, _fd, static_cast<off_t>(untype(offset)));
  if (res == MAP_FAILED) {
    ZErrno err;
    LOG(RTLOG_FATAL, "Failed to map memory (%s)", err.to_string());
  }
}

void ZPhysicalMemoryBacking::unmap(zaddress_unsafe addr, size_t size, zbacking_offset offset) const {
  if (_use_anon) {
    assert(untype(addr) % ZGranuleSize == 0);
    assert(untype(offset) % ZGranuleSize == 0);
    assert(size % ZGranuleSize == 0);
    assert(untype(offset) + size <= _size);
    const uintptr_t src = untype(addr);
    const uintptr_t dst = _anon_base + untype(offset);
    z_mremap_move_range(src, dst, size);
    const void* const placeholder = mmap(reinterpret_cast<void*>(src), size, PROT_NONE,
                                         MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    if (placeholder == MAP_FAILED) {
      ZErrno err;
      LOG(RTLOG_FATAL, "Failed to restore heap placeholder (%s)", err.to_string());
    }
    return;
  }
  (void)offset;
  // Note that we must keep the address space reservation intact and just detach
  // the backing memory. For this reason we map a new anonymous, non-accessible
  // and non-reserved page over the mapping instead of actually unmapping.
  const void* const res = mmap((void*)untype(addr), size, PROT_NONE, MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
  if (res == MAP_FAILED) {
    ZErrno err;
    LOG(RTLOG_FATAL, "Failed to map memory (%s)", err.to_string());
  }
}

void ZPhysicalMemoryBacking::populate(zaddress_unsafe addr, size_t size) const {
  if (size == 0 || !z_madv_populate_write_supported.load(std::memory_order_relaxed)) {
    return;
  }
  if (madvise(reinterpret_cast<void*>(untype(addr)), size, MADV_POPULATE_WRITE) != 0) {
    if (errno == EINVAL || errno == ENOSYS) {
      z_madv_populate_write_supported.store(false, std::memory_order_relaxed);
    }
  }
}

} // namespace MapleRuntime
