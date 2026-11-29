#include "Heap/z/zForwardingAllocator.hpp"
#include "Base/Globals.h"
#include "Base/Log.h"

namespace MapleRuntime {

ZForwardingAllocator::ZForwardingAllocator() : _start(nullptr), _end(nullptr), _top(nullptr) {}

ZForwardingAllocator::~ZForwardingAllocator() { std::free(_start); }

bool ZForwardingAllocator::release_if_large()
{
    if (size() <= MB) {
        return false;
    }
    reset(0);
    return true;
}

void ZForwardingAllocator::reset(size_t size)
{
    // The previous set's forwardings have been destroyed before reuse.
    // Drop peak storage explicitly when downsizing a large forwarding arena.
    if (size == 0) {
        std::free(_start);
        _start = nullptr;
    } else {
        if (size < this->size()) {
            release_if_large();
        }
        _start = static_cast<char*>(std::realloc(_start, size));
        CHECK_DETAIL(_start != nullptr, "Cannot allocate %zu bytes for forwarding", size);
    }
    _top.store(_start, std::memory_order_relaxed);
    _end = _start == nullptr ? nullptr : _start + size;
}

} // namespace MapleRuntime
