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
