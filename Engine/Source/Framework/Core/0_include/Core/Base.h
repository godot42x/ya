#pragma once

#include "Core/Common/Warnings.h"

#include "Core/Common/FWD-std.h"
#include "Core/Common/FWD.h"
#include "Core/Api.h"


#if _WIN32
    #define PLATFORM_BREAK() __debugbreak()
#elif defined(__clang__) || defined(__GNUC__)
    #define PLATFORM_BREAK() __builtin_trap()
#else
    #define PLATFORM_BREAK()
#endif


#if _WIN32
    #define FUNCTION_SIG __FUNCSIG__
#elif defined(__clang__) || defined(__GNUC__)
    #define FUNCTION_SIG __PRETTY_FUNCTION__
#else
    #define FUNCTION_SIG
#endif


#define USE_VULKAN 1
#define USE_STB_IMG 1
#define USE_SDL 1
// NOTE: FORWARD macro removed — pipeline selection is now runtime via RenderRuntime::ERenderPipeline



struct DefaultAllocator
{
    template <typename T>
    static T* allocate(std::size_t size)
    {
        return static_cast<T*>(malloc(size));
    }

    template <typename T>
    static void deallocate(T* ptr)
    {
        free(ptr);
    }
};

/// The default allocator for the process, defined in Core/Base.cpp.
///
/// A header-local `inline static` would be one copy per image in a release build
/// (the executable's symbols are hidden), and "which default allocator" is a
/// property of the process, not of the module that included the header.
YA_CORE_API extern DefaultAllocator defaultAllocator;

#define CASE_ENUM_TO_STR(x) \
    case x:                 \
        return #x;


// Portable strncpy_s (MSVC Annex K).
// On Windows the CRT provides it; on other platforms we provide an inline implementation.
// _TRUNCATE means "copy at most destSize-1 bytes and always null-terminate".
#include <cstring>
#if !defined(_WIN32)
    #ifndef _TRUNCATE
        #define _TRUNCATE ((size_t)-1)
    #endif
    inline int strncpy_s(char *dest, size_t destSize, const char *src, size_t count)
    {
        if (!dest || destSize == 0) return 22; // EINVAL
        if (!src) { dest[0] = '\0'; return 22; }
        size_t copyCount = (count == _TRUNCATE) ? destSize - 1 : count;
        if (copyCount >= destSize) copyCount = destSize - 1;
        std::memcpy(dest, src, copyCount);
        dest[copyCount] = '\0';
        return 0;
    }
    template <size_t N>
    inline int strncpy_s(char (&dest)[N], const char *src, size_t count)
    {
        return strncpy_s(dest, N, src, count);
    }
#endif
