#include "Core/Base.h"

#if USE_STB_IMG

// stb_image is a C library with no export macro, so a shared module cannot
// hand its functions across a DLL boundary -- the symbols simply never appear
// in an export table. This importer calls stbi_info_from_memory to read
// embedded image headers, so it compiles the implementation itself. The
// source is one header and the linker keeps only what is referenced.
#define STB_IMAGE_IMPLEMENTATION

#include "stb_image.h"

#endif
