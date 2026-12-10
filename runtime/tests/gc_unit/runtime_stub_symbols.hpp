// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#ifndef MRT_TEST_RUNTIME_STUB_SYMBOLS_HPP
#define MRT_TEST_RUNTIME_STUB_SYMBOLS_HPP

#include <cstdio>
#include <cstring>
#include <vector>
#include "gc_unittest.hpp"
#ifdef _WIN64
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#ifdef __linux__
#include <elf.h>
#endif

namespace MapleRuntime::GcUnit {
inline uintptr_t RuntimeEntry(const char* name)
{
#ifdef _WIN64
    HMODULE module = GetModuleHandleA("libcangjie-runtime.dll");
    if (module == nullptr) { module = GetModuleHandleA(nullptr); }
    return reinterpret_cast<uintptr_t>(GetProcAddress(module, name));
#else
    return reinterpret_cast<uintptr_t>(dlsym(RTLD_DEFAULT, name));
#endif
}

// The production ELF deliberately hides unwind labels. Read the loaded SO's
// ordinary symbol table instead of exporting test-only ABI or guessing bounds.
// Tests require the unstripped build product, not a separately rebuilt stub.
inline uintptr_t RuntimeStubSymbol(const char* name)
{
    if (const uintptr_t exported = RuntimeEntry(name)) { return exported; }
#ifdef __linux__
    Dl_info image {};
    GC_EXPECT_TRUE(dladdr(reinterpret_cast<void*>(RuntimeEntry("CJ_MCC_C2NStub")), &image) != 0);
    FILE* file = std::fopen(image.dli_fname, "rb");
    GC_EXPECT_TRUE(file != nullptr);
    std::fseek(file, 0, SEEK_END);
    const long length = std::ftell(file);
    std::rewind(file);
    if (length <= 0) { std::fclose(file); GC_EXPECT_TRUE(length > 0); }
    std::vector<unsigned char> bytes(static_cast<size_t>(length));
    const size_t read = std::fread(bytes.data(), 1, bytes.size(), file);
    std::fclose(file);
    GC_EXPECT_EQ(read, bytes.size());
#if __SIZEOF_POINTER__ == 8
    using Header = Elf64_Ehdr;
    using Section = Elf64_Shdr;
    using Symbol = Elf64_Sym;
#else
    using Header = Elf32_Ehdr;
    using Section = Elf32_Shdr;
    using Symbol = Elf32_Sym;
#endif
    GC_EXPECT_TRUE(bytes.size() >= sizeof(Header));
    Header header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    GC_EXPECT_TRUE(std::memcmp(header.e_ident, ELFMAG, SELFMAG) == 0);
    GC_EXPECT_EQ(header.e_shentsize, sizeof(Section));
    GC_EXPECT_TRUE(header.e_shoff + size_t(header.e_shnum) * sizeof(Section) <= bytes.size());
    auto section = [&](size_t index) {
        GC_EXPECT_TRUE(index < header.e_shnum);
        Section result;
        std::memcpy(&result, bytes.data() + header.e_shoff + index * sizeof(Section), sizeof(result));
        GC_EXPECT_TRUE(result.sh_type == SHT_NOBITS || result.sh_offset + result.sh_size <= bytes.size());
        return result;
    };
    for (size_t i = 0; i < header.e_shnum; ++i) {
        const Section symbols = section(i);
        if (symbols.sh_type != SHT_SYMTAB) { continue; }
        GC_EXPECT_EQ(symbols.sh_entsize, sizeof(Symbol));
        const Section strings = section(symbols.sh_link);
        uintptr_t anchorValue = 0;
        uintptr_t targetValue = 0;
        bool foundTarget = false;
        for (size_t offset = 0; offset + sizeof(Symbol) <= symbols.sh_size; offset += sizeof(Symbol)) {
            Symbol symbol;
            std::memcpy(&symbol, bytes.data() + symbols.sh_offset + offset, sizeof(symbol));
            if (symbol.st_shndx == SHN_UNDEF || symbol.st_name >= strings.sh_size) { continue; }
            const char* text = reinterpret_cast<const char*>(bytes.data() + strings.sh_offset + symbol.st_name);
            const size_t available = strings.sh_size - symbol.st_name;
            if (std::memchr(text, 0, available) == nullptr) { continue; }
            if (std::strcmp(text, "CJ_MCC_C2NStub") == 0) { anchorValue = symbol.st_value; }
            if (std::strcmp(text, name) == 0) { targetValue = symbol.st_value; foundTarget = true; }
        }
        if (anchorValue != 0 && foundTarget) {
            // dli_fbase can be the first mapping, not the ELF load bias when
            // the first PT_LOAD has a nonzero p_vaddr.
            return RuntimeEntry("CJ_MCC_C2NStub") - anchorValue + targetValue;
        }
    }
#endif
    std::fprintf(stderr, "Missing runtime stub symbol %s (use the unstripped product)\n", name);
    GC_EXPECT_TRUE(false);
    return 0;
}
} // namespace MapleRuntime::GcUnit
#endif
