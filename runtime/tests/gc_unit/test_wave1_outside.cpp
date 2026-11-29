// Copyright (c) Huawei Technologies Co., Ltd. 2026. All rights reserved.
// Licensed under Apache-2.0 with Runtime Library Exception.
#include "Cangjie.h"
#include "Common/ScopedObjectAccess.h"
#include "Heap/z/zHeap.hpp"
#include "Heap/z/zPage.hpp"
#include "Heap/z/zThreadLocalAllocBuffer.hpp"
#include "Mutator/MutatorManager.h"
#include "ObjectModel/MObject.h"
#include "TypeInfoManager.h"
#include "gc_allocation_flags.hpp"
#include "gc_unittest.hpp"
#include <cstring>

using namespace MapleRuntime;

namespace {
bool filled(uintptr_t begin, size_t bytes, unsigned char value)
{
    const auto* data = reinterpret_cast<const unsigned char*>(begin);
    for (size_t i = 0; i < bytes; ++i) {
        if (data[i] != value) { return false; }
    }
    return true;
}

void* smallOutside(void*)
{
    alignas(TypeInfo) static unsigned char metadata[3][sizeof(TypeInfo)]{};
    TypeInfoManager::GetTypeInfoManager().NoteTypeInfoImage(reinterpret_cast<uintptr_t>(metadata), sizeof(metadata));
    auto alloc = [&](unsigned index, size_t size) {
        auto* type = reinterpret_cast<TypeInfo*>(metadata[index]);
        type->SetType(TypeKind::TYPE_KIND_CLASS);
        type->SetInstanceSize(size - TYPEINFO_PTR_SIZE);
        return reinterpret_cast<uintptr_t>(MObject::NewObject(type, size, AllocType::MOVEABLE_OBJECT));
    };
    AllocBuffer* buffer = AllocBuffer::GetAllocBuffer();
    buffer->RetireTLAB(false);
    {
        ScopedEnterSaferegion safe(false);
        ScopedStopTheWorld pause("retire shared eden pages");
        Heap::GetHeap().object_allocator().retire_pages(kPageAgeRangeEden);
    }
    ZPage* page = Heap::alloc_page(ZPageSizeSmall, ZPageType::small, PageAge::eden,
                                   MapleRuntime::GcUnit::NonBlockingAllocationFlags());
    if (!page) { return reinterpret_cast<void*>(1); }
    const uintptr_t start = page->GetRegionStart();
    std::memset(reinterpret_cast<void*>(start), 0xa5, ZPageSizeSmall);
    Heap::free_page(page);
    if (alloc(0, 128) != start) { return reinterpret_cast<void*>(2); }
    const uintptr_t next = start + buffer->TLABSize();
    // Retain enough tail to force a small allocation outside this TLAB.
    const size_t tail = buffer->RefillWasteLimit() + 64;
    if (buffer->TLABFree() < tail + 64) { return reinterpret_cast<void*>(3); }
    const size_t consume = buffer->TLABFree() - tail;
    if (alloc(1, consume) != start + 128) { return reinterpret_cast<void*>(4); }
    const size_t size = tail + 64;
    const size_t header = sizeof(BaseObject);
    if (!filled(next + header, size - header, 0xa5)) { return reinterpret_cast<void*>(5); }
    const uintptr_t object = alloc(2, size);
    const bool same = object == next;
    const bool retained = buffer->TLABFree() == tail;
    const bool cleared = same && filled(object + header, size - header, 0);
    std::fprintf(stderr, "SMALL_OUTSIDE reused=%d retained=%d size=%zu initial_byte=165 zero=%d\n",
                 same, retained, size, cleared);
    return same && retained && cleared ? nullptr : reinterpret_cast<void*>(6);
}
}

GC_RUNTIME_OTHER_VM_TEST(Wave1Refill, DirtySmallObjectOutsideRetainedTLAB)
{
    RuntimeParam param{};
    param.heapParam.heapSize = 512 * 1024;
    param.coParam.processorNum = 1;
    GC_EXPECT_EQ(InitCJRuntime(&param), E_OK);
    CJThreadHandle handle = RunCJTask(smallOutside, nullptr);
    GC_EXPECT_TRUE(handle != nullptr);
    void* result = nullptr;
    GC_EXPECT_EQ(GetTaskRet(handle, &result), E_OK);
    ReleaseHandle(handle);
    GC_EXPECT_EQ(reinterpret_cast<uintptr_t>(result), uintptr_t{0});
    GC_EXPECT_EQ(FiniCJRuntime(), E_OK);
}
