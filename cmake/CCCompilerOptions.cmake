# Compiler flags shared by every native target.
include_guard(GLOBAL)

option(CC_NATIVE_ARCH "Optimise for the build machine (-march=native)" ON)

# cc_target_arch_flags(<target>): -march=native where it is safe.
#
# MinGW-w64 GCC on Windows cannot keep the stack 32-byte aligned (the Win64 ABI only guarantees 16 bytes), so
# AVX/AVX2 code that spills __m256 values with aligned moves (vmovaps) faults at random. The assembler option
# -muse-unaligned-vector-move (binutils >= 2.38) rewrites those moves as unaligned ones, which keeps -march=native
# safe at no measurable cost on Skylake-class CPUs.
function(cc_target_arch_flags target)
    if(NOT CC_NATIVE_ARCH)
        return()
    endif()
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -march=native)
        if(MINGW)
            target_compile_options(${target} PRIVATE -Wa,-muse-unaligned-vector-move)
        endif()
    endif()
endfunction()

# cc_target_warnings(<target>): the project's warning level.
function(cc_target_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(${target} PRIVATE /W3 /permissive- /utf-8 /Zc:__cplusplus)
    endif()
endfunction()

# cc_target_platform_defs(<target>): Windows headers without the min/max macros and with the Unicode API.
function(cc_target_platform_defs target)
    if(WIN32)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _USE_MATH_DEFINES)
    endif()
endfunction()

# cc_link_openmp(<target>): OpenMP for the per-vertex skin/hair loops.
# FindOpenMP hands MinGW the import library (libgomp.dll.a) by absolute path, which -static cannot override, so the
# program would need libgomp-1.dll at run time. On MinGW, link the static archive instead: the executables stay
# self-contained (no MinGW DLLs to ship).
function(cc_link_openmp target)
    if(NOT OpenMP_CXX_FOUND)
        return()
    endif()
    if(MINGW)
        # libgomp.a calls dlopen/dlsym (offload plugins); MinGW provides them in the static dlfcn-win32 archive,
        # which in turn needs psapi.
        find_library(CC_LIBGOMP_STATIC NAMES libgomp.a HINTS ${CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES})
        find_library(CC_LIBDL_STATIC NAMES libdl.a HINTS ${CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES})
        if(CC_LIBGOMP_STATIC AND CC_LIBDL_STATIC)
            target_compile_options(${target} PRIVATE -fopenmp)
            target_link_libraries(${target} PRIVATE "${CC_LIBGOMP_STATIC}" "${CC_LIBDL_STATIC}" psapi Threads::Threads)
            return()
        endif()
        message(WARNING "cc_link_openmp(${target}): static libgomp.a/libdl.a not found; "
                        "the program will need libgomp-1.dll (and its MinGW dependencies) at run time")
    endif()
    target_link_libraries(${target} PRIVATE OpenMP::OpenMP_CXX)
endfunction()
