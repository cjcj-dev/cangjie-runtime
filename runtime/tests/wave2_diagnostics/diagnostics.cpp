// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Cangjie.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" bool MCC_DumpCJHeapData(int fd);

// Make /dev/full fail at the record, independently of fclose. Regular files
// retain their normal buffering and exercise the published profile header.
extern "C" FILE* fdopen(int fd, const char* mode)
{
    static const auto openStream = reinterpret_cast<FILE* (*)(int, const char*)>(dlsym(RTLD_NEXT, "fdopen"));
    FILE* stream = openStream(fd, mode);
    struct stat st {}, full {};
    if (stream && fstat(fd, &st) == 0 && stat("/dev/full", &full) == 0 &&
        S_ISCHR(st.st_mode) && st.st_rdev == full.st_rdev && setvbuf(stream, nullptr, _IONBF, 0) != 0) {
        std::abort();
    }
    return stream;
}

static bool Check(const char* name, bool value)
{
    std::printf("ASSERT %s %s\n", name, value ? "PASS" : "FAIL");
    return value;
}

int main(int argc, char** argv)
{
    if (argc != 2) { return 2; }
    RuntimeParam param {};
    param.coParam.processorNum = 2;
    if (InitCJRuntime(&param) != E_OK) { return 2; }
    bool ok = true;
    if (std::strcmp(argv[1], "loader") == 0) {
        ok &= Check("missing image rejected", LoadCJLibrary("/dev/null/wave2-missing.so") != E_OK);
        ok &= Check("ordinary library loaded", LoadCJLibrary("libm.so.6") == E_OK);
    } else if (std::strcmp(argv[1], "dump") == 0) {
        FILE* file = std::tmpfile();
        int full = open("/dev/full", O_WRONLY);
        if (file == nullptr || full < 0) { return 2; }
        ok &= Check("writable dump accepted", MCC_DumpCJHeapData(fileno(file)));
        char header[sizeof("CANGJIE PROFILE 1.0.2")] {};
        ok &= Check("profile header", pread(fileno(file), header, sizeof(header), 0) == sizeof(header) &&
            std::memcmp(header, "CANGJIE PROFILE 1.0.2", sizeof(header)) == 0);
        ok &= Check("write failure reported", !MCC_DumpCJHeapData(full));
        ok &= Check("caller owns descriptor", fcntl(full, F_GETFD) >= 0);
        close(full);
        std::fclose(file);
    } else {
        return 2;
    }
    return FiniCJRuntime() == E_OK && ok ? 0 : 1;
}
