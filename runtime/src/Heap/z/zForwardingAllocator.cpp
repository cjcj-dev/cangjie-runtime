#include "Heap/z/zForwardingAllocator.hpp"
#include "Base/Globals.h"
#include "Base/Log.h"

namespace MapleRuntime {

ZForwardingAllocator::ZForwardingAllocator() : _start(nullptr), _end(nullptr), _top(nullptr) {}

ZForwardingAllocator::~ZForwardingAllocator() { std::free(_start); }

void ZForwardingAllocator::reset(size_t size)
{
    // The previous set's forwardings have been destroyed before reuse.
    // Drop peak storage explicitly when downsizing a large forwarding arena.
    if (size == 0 || (this->size() > MB && size < this->size())) {
        std::free(_start);
        _start = nullptr;
    }
    if (size != 0) {
        _start = static_cast<char*>(std::realloc(_start, size));
        CHECK_DETAIL(_start != nullptr, "Cannot allocate %zu bytes for forwarding", size);
    }
    _top.store(_start, std::memory_order_relaxed);
    _end = _start == nullptr ? nullptr : _start + size;
}

} // namespace MapleRuntime
