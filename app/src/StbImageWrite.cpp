// stb_image_write implementation in its own translation unit. It was compiled inside main.cpp, which builds at
// CC_MAIN_TU_OPT (-O1): the PNG encoder dominates studio.capture_viewport and lost ~25 % there. Here it gets the
// build type's flags (-O3 in release).
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   // third-party code
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
