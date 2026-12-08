#include "Core/Memory/Allocator.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>

#if defined(_MSC_VER)
    #include <intrin.h>
#endif

namespace ya::memory
{

namespace detail
{

/// The one set of allocation counters for the process. Defined here, in Core,
/// and reached through the exported symbol rather than an `inline static` in the
/// header: in a release build the executable's symbols are hidden, so an inline
/// copy would exist once in the binary and once in Core and every reader would
/// see whichever copy its own image happened to get.
FAllocatorCounters g_allocatorCounters{};

/// Pointers produced by _aligned_malloc, the only blocks that must be released
/// with _aligned_free.
///
/// A std::unordered_set would be a static object that allocates while it is
/// being constructed -- and it would allocate through this very allocator,
/// before the allocator is usable. These slots are plain data with a static
/// initializer, so they exist before any dynamic initialization runs.
struct FAlignedBlocks
{
    static constexpr std::size_t kCapacity = 4096;

    std::atomic_flag         lock = ATOMIC_FLAG_INIT;
    std::atomic<std::size_t> count{0};
    void*                    slots[kCapacity] = {};
};

FAlignedBlocks g_alignedBlocks{};

/// Over-aligned blocks are rare and short-lived relative to ordinary ones; a
/// fixed table is enough in practice. Running out must fail the allocation:
/// handing back an unrecorded _aligned_malloc block would make deallocate()
/// pass it to std::free, which is the heap corruption this table exists to
/// prevent.
[[nodiscard]] bool recordAlignedBlock(void* pointer)
{
    while (g_alignedBlocks.lock.test_and_set(std::memory_order_acquire)) {
    }
    const std::size_t index = g_alignedBlocks.count.load(std::memory_order_relaxed);
    bool              recorded = index < FAlignedBlocks::kCapacity;
    if (recorded) {
        g_alignedBlocks.slots[index] = pointer;
        g_alignedBlocks.count.store(index + 1, std::memory_order_relaxed);
    }
    g_alignedBlocks.lock.clear(std::memory_order_release);
    return recorded;
}

[[nodiscard]] bool forgetAlignedBlock(void* pointer)
{
    bool found = false;
    while (g_alignedBlocks.lock.test_and_set(std::memory_order_acquire)) {
    }
    const std::size_t count = g_alignedBlocks.count.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i < count; ++i) {
        if (g_alignedBlocks.slots[i] == pointer) {
            g_alignedBlocks.slots[i] = g_alignedBlocks.slots[count - 1];
            g_alignedBlocks.count.store(count - 1, std::memory_order_relaxed);
            found = true;
            break;
        }
    }
    g_alignedBlocks.lock.clear(std::memory_order_release);
    return found;
}

} // namespace detail

namespace
{

/// The owner a thread charges its allocations to. Trivially initialized, so
/// there is no dynamic-initialization order to get wrong: the process
/// allocator may run before any of that has happened.
thread_local EMemoryOwner t_owner = EMemoryOwner::Untagged;

[[nodiscard]] std::size_t alignUp(std::size_t size, std::size_t alignment)
{
    return (size + alignment - 1) & ~(alignment - 1);
}

// ---------------------------------------------------------------------------
// Size side table
//
// Every allocation records the size the caller asked for, because almost every
// call through the global `operator delete` carries none and without a record
// "live bytes" is really a running total.
//
// It is a table rather than a header in front of the block on purpose. A header
// makes our pointers *not* malloc pointers: the block the platform (or another
// image that never went through this layer) has to free is offset from what we
// returned, and any cross-boundary free -- a third-party dylib releasing
// something we allocated, or one of our images freeing a block another image
// allocated -- would hand `free` a pointer it never saw. Keeping the pointer
// pristine costs one hash and one probe per allocation and makes the layer
// invisible at the boundary in both directions.
// ---------------------------------------------------------------------------

#ifdef YA_BUILD_MODE_PROFILE

/// Open addressing with linear probing, insert-only: an entry is never removed,
/// because a freed address is reused rather than abandoned, so re-recording the
/// same key overwrites it. Tombstones and rehash are what deletion would cost,
/// and neither buys anything here.
struct FSizeSlot
{
    uintptr_t key = 0; // 0 means empty
    uint64_t  size = 0;
};

/// Sized to the peak number of *distinct addresses* a run holds at once, not to
/// the number of allocations it makes: an address that is freed and handed out
/// again is one entry for the whole run. The measured peak for the 2D/3D
/// PerfLab scenes is about 300k live blocks; this leaves headroom without
/// spending real memory (untouched pages of a zero-filled array cost nothing).
constexpr uint32_t kSizeTableBits  = 19;
constexpr uint32_t kSizeTableSlots = 1u << kSizeTableBits;
constexpr uint64_t kSizeTableMask  = kSizeTableSlots - 1;

FSizeSlot g_sizeTable[kSizeTableSlots];
std::atomic_flag g_sizeTableLock = ATOMIC_FLAG_INIT;
/// Set once the table is full: accounting degrades to the sized-delete hint
/// instead of lying, and the report says so.
std::atomic<bool> g_sizeTableFull{false};

[[nodiscard]] uint64_t sizeSlotOf(const void* pointer)
{
    const uint64_t key = reinterpret_cast<uintptr_t>(pointer);
    // malloc hands out 16-byte-aligned blocks; skipping those low bits keeps
    // the low bits of the hash from being constant.
    return (key >> 4) * 0x9E3779B97F4A7C15ull;
}

void lockSizeTable() noexcept
{
    while (g_sizeTableLock.test_and_set(std::memory_order_acquire)) {
#if defined(_MSC_VER)
    #if defined(_M_X64) || defined(_M_IX86)
        ::_mm_pause();
    #elif defined(_M_ARM64)
        __yield();
    #endif
#elif defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#endif
    }
}

void unlockSizeTable() noexcept
{
    g_sizeTableLock.clear(std::memory_order_release);
}

void recordAllocationSize(void* pointer, std::size_t size) noexcept
{
    const uintptr_t key = reinterpret_cast<uintptr_t>(pointer);
    if (key == 0) {
        return;
    }
    lockSizeTable();
    uint64_t index = sizeSlotOf(pointer) & kSizeTableMask;
    for (uint32_t probe = 0; probe < kSizeTableSlots; ++probe) {
        FSizeSlot& slot = g_sizeTable[index];
        if (slot.key == 0) {
            slot.key  = key;
            slot.size = size;
            unlockSizeTable();
            return;
        }
        if (slot.key == key) {
            // Same address handed out again: the old entry is stale by
            // definition, so overwriting is the whole update.
            slot.size = size;
            unlockSizeTable();
            return;
        }
        index = (index + 1) & kSizeTableMask;
    }
    g_sizeTableFull.store(true, std::memory_order_relaxed);
    unlockSizeTable();
}

/// The size recorded for `pointer`, or false when the table has no entry for
/// it (a pointer this layer never handed out, or one recorded before the table
/// was full).
[[nodiscard]] bool lookupAllocationSize(const void* pointer, std::size_t& outSize) noexcept
{
    const uintptr_t key = reinterpret_cast<uintptr_t>(pointer);
    if (key == 0) {
        return false;
    }
    lockSizeTable();
    uint64_t index = sizeSlotOf(pointer) & kSizeTableMask;
    bool     found = false;
    for (uint32_t probe = 0; probe < kSizeTableSlots; ++probe) {
        const FSizeSlot& slot = g_sizeTable[index];
        if (slot.key == key) {
            outSize = static_cast<std::size_t>(slot.size);
            found   = true;
            break;
        }
        if (slot.key == 0) {
            break;
        }
        index = (index + 1) & kSizeTableMask;
    }
    unlockSizeTable();
    return found;
}

[[nodiscard]] bool sizeTableFull() noexcept
{
    return g_sizeTableFull.load(std::memory_order_relaxed);
}

#else

// Not counting: no sizes to keep, and nothing between the caller and malloc.

void  recordAllocationSize(void*, std::size_t) noexcept {}
bool  lookupAllocationSize(const void*, std::size_t&) noexcept { return false; }
bool  sizeTableFull() noexcept { return false; }

#endif // YA_BUILD_MODE_PROFILE

} // namespace

void* MallocAllocator::allocate(std::size_t size, std::size_t alignment)
{
    // The standard requires a distinct, non-null pointer for a zero-size
    // request, so zero is rounded to one byte rather than handed to malloc.
    const std::size_t bytes = size == 0 ? 1 : size;

    // Only genuinely over-aligned requests are special. malloc already satisfies
    // alignof(max_align_t), and both CRTs reject an alignment below sizeof(void*)
    // (MSVC has no std::aligned_alloc at all), so an alignof(T) of 1, 2 or 4 --
    // glm::mat4 asks for one -- must still land on plain malloc.
    //
    // The common path must return a pointer the platform's own free() accepts: this
    // layer is installed process-wide and third-party images (assimp, SDL, freetype)
    // free what we hand them, so an ordinary block may never come from
    // _aligned_malloc -- the two heaps are not interchangeable.
    if (alignment <= alignof(std::max_align_t)) {
        return std::malloc(bytes);
    }
#if defined(_WIN32)
    // _aligned_malloc is the only over-aligned allocator MSVC offers. It is paired
    // with _aligned_free in deallocate(), never with free(), so the address is
    // recorded: deallocate() has no other way to tell the two apart.
    void* pointer = _aligned_malloc(bytes, alignment);
    if (pointer != nullptr && !detail::recordAlignedBlock(pointer)) {
        _aligned_free(pointer);
        return nullptr;
    }
    return pointer;
#else
    // aligned_alloc also demands a size that is a multiple of the alignment.
    return std::aligned_alloc(alignment, alignUp(bytes, alignment));
#endif
}

void MallocAllocator::deallocate(void* pointer, std::size_t) noexcept
{
    if (pointer == nullptr) {
        return;
    }
    // Matches allocate(): plain blocks came from std::malloc (std::free handles them),
    // and only over-aligned Windows blocks came from _aligned_malloc, which pairs
    // solely with _aligned_free. Everything else -- the overwhelming majority --
    // must reach the platform free() so a block can cross an image boundary.
#if defined(_WIN32)
    if (detail::forgetAlignedBlock(pointer)) {
        _aligned_free(pointer);
    } else {
        std::free(pointer);
    }
#else
    std::free(pointer);
#endif
}

std::string_view toMemoryOwnerLabel(EMemoryOwner owner)
{
    switch (owner) {
    case EMemoryOwner::Untagged:
        return "untagged";
    case EMemoryOwner::Resource:
        return "resource";
    case EMemoryOwner::Render:
        return "render";
    case EMemoryOwner::Script:
        return "script";
    }
    return "unknown";
}

MemoryOwnerScope::MemoryOwnerScope(EMemoryOwner owner)
    : _previous(t_owner)
{
    t_owner = owner;
}

MemoryOwnerScope::~MemoryOwnerScope()
{
    t_owner = _previous;
}

template <AllocatorBackend Backend>
EMemoryOwner CountingAllocator<Backend>::currentOwner()
{
    return t_owner;
}

template <AllocatorBackend Backend>
FAllocatorStats CountingAllocator<Backend>::stats()
{
    FAllocatorStats stats;
    stats.bSupported = true;
    for (uint32_t owner = 0; owner < kMemoryOwnerCount; ++owner) {
        FAllocatorBucketStats& bucket = stats.buckets[owner];
        bucket.liveBytes       = detail::g_allocatorCounters.liveBytes[owner].load(std::memory_order_relaxed);
        bucket.liveAllocations = detail::g_allocatorCounters.liveAllocations[owner].load(std::memory_order_relaxed);
        bucket.totalAllocCount = detail::g_allocatorCounters.totalAllocCount[owner].load(std::memory_order_relaxed);
        bucket.totalAllocBytes = detail::g_allocatorCounters.totalAllocBytes[owner].load(std::memory_order_relaxed);
        bucket.totalFreeCount  = detail::g_allocatorCounters.totalFreeCount[owner].load(std::memory_order_relaxed);
        bucket.totalFreeBytes  = detail::g_allocatorCounters.totalFreeBytes[owner].load(std::memory_order_relaxed);
    }
    return stats;
}

// The counting instantiation this build routes through. Explicitly
// instantiated here so its counters exist in exactly one image (Core) and
// `allocatorStatsSnapshot` reads the same set `processAllocate` updates.
template struct CountingAllocator<MallocAllocator>;

void* processAllocate(std::size_t size, std::size_t alignment)
{
    // The pointer handed back is exactly the block the backend returned: no
    // header, no offset. Whoever frees it -- this layer, another of our images,
    // or a third-party library that owns it -- is handing `free` a pointer it
    // really was given.
    void* pointer = ProcessAllocator::allocate(size, alignment);
    if (pointer != nullptr) {
        recordAllocationSize(pointer, size);
    }
    return pointer;
}

void processDeallocate(void* pointer, std::size_t size) noexcept
{
    if (pointer == nullptr) {
        return;
    }

    // The recorded size is the one to give back; the hint covers a pointer this
    // layer never handed out, and must not crash trying.
    std::size_t live = size;
    (void)lookupAllocationSize(pointer, live);

    ProcessAllocator::deallocate(pointer, live);
}

FAllocatorStats allocatorStatsSnapshot()
{
    FAllocatorStats stats = ProcessAllocator::stats();
    // False means some allocations could not be recorded and their live bytes
    // are only as good as the sized-delete hints. Reported rather than hidden.
    stats.sizeTableComplete = !sizeTableFull();
    return stats;
}

} // namespace ya::memory
