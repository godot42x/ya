#pragma once

// ============================================================================
// Platform export macro.
//
// This header only resolves the platform side of symbol visibility. Each
// module's export macro (YA_CORE_API / YA_RHI_API / ...) is injected by
// `ya_std_module` in the module's own xmake.lua, as two halves:
//
//   the module's own target   <MACRO>=YA_API_EXPORT_BUILD    (it defines them)
//   every dependent target    <MACRO>=YA_API_EXPORT_IMPORT   (it only uses them)
//
// so core stays unaware of the module list and no module table lives in a
// shared header. The split is what keeps the direction right: one TU is the
// build side of exactly one module and the import side of every other one, so
// a single flag per TU can only describe one of those.
//
//   YA_SHARED=1      the TU is compiled against shared libraries
// ============================================================================

#if defined(_WIN32)
    #if defined(YA_SHARED) && YA_SHARED
        #define YA_API_EXPORT_BUILD __declspec(dllexport)
        #define YA_API_EXPORT_IMPORT __declspec(dllimport)
    #else
        #define YA_API_EXPORT_BUILD
        #define YA_API_EXPORT_IMPORT
    #endif
#elif defined(__GNUC__) || defined(__clang__)
    // POSIX export attribute: marks the annotated declaration as part of the
    // module's public ABI. A module is compiled with -fvisibility=hidden, so
    // only annotated symbols (and, for a class, its typeinfo and vtable) stay
    // visible to other shared images. The attribute is correct on both sides of
    // the boundary: on the import side it tells the compiler the symbol is
    // defined elsewhere with default visibility instead of emitting a private
    // local copy -- this is what makes cross-image RTTI and type_index keys
    // resolve to a single definition rather than one per image.
    // Both halves are the same attribute here: on POSIX the direction is not part of the
// declaration, and forcing default visibility on an import is what makes cross-image
// RTTI and type_index keys resolve to a single definition instead of one per image.
#define YA_API_EXPORT_BUILD __attribute__((visibility("default")))
#define YA_API_EXPORT_IMPORT __attribute__((visibility("default")))
#else
    #define YA_API_EXPORT_BUILD
    #define YA_API_EXPORT_IMPORT
#endif

// Historical aggregate aliases, kept for the transition period. They resolve to the import
// side so a stale injection keeps consumers working and fails loudly on a definition side.
#define YA_API_EXPORT YA_API_EXPORT_IMPORT
#define ENGINE_API YA_API_EXPORT_IMPORT
