#include <fcntl.h>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <unistd.h>

extern "C" bool CJ_MCC_DumpCJHeapData(int fd);
extern "C" bool CJ_MCC_StartCpuProfiling();
extern "C" bool CJ_MCC_StopCpuProfiling(int fd);
extern "C" void CJ_MRT_CjRuntimeInit();

namespace {
bool HasRecord(const uint8_t* data, size_t size, uint8_t kind)
{
    for (size_t i = 0; i + 6 <= size; ++i) {
        if (std::memcmp(data + i, "CJDG", 4) == 0 && data[i + 4] == 1 && data[i + 5] == kind) {
            return true;
        }
    }
    return false;
}
}

int main()
{
    CJ_MRT_CjRuntimeInit();
    const char* path = "/tmp/cjcj_diag_live.bin";
    int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
    if (fd < 0) {
        return 10;
    }
    bool heap = CJ_MCC_DumpCJHeapData(fd);
    bool start = CJ_MCC_StartCpuProfiling();
    bool duplicateStart = CJ_MCC_StartCpuProfiling();
    bool stop = CJ_MCC_StopCpuProfiling(fd);
    bool duplicateStop = CJ_MCC_StopCpuProfiling(fd);
    if (!heap || !start || duplicateStart || !stop || duplicateStop) {
        return 11;
    }
    uint8_t data[128] = {};
    ssize_t size = pread(fd, data, sizeof(data), 0);
    close(fd);
    unlink(path);
    bool expectFormat = std::getenv("DIAG_EXPECT_FORMAT") != nullptr;
    if (size < 0 || (expectFormat &&
        (size < 64 || !HasRecord(data, static_cast<size_t>(size), 1) ||
         !HasRecord(data, static_cast<size_t>(size), 2)))) {
        return 12;
    }
    std::printf("DIAG_LIVE_PASS bytes=%zd heap=1 cpu_start=1 cpu_stop=1 records=%s\n", size,
        expectFormat ? "heap,cpu" : "legacy-control");
    return 0;
}
