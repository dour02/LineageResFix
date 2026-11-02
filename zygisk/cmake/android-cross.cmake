# 交叉编译到 Android 的通用工具链文件。
# 两种用法：
#   1. 完整 NDK：传 -DLRF_NDK=/path/to/ndk（使用 NDK 自带 clang，sysroot 自动）
#   2. 宿主 clang + 单独的 NDK sysroot：传 -DLRF_CLANG_DIR=/usr/bin -DLRF_SYSROOT=... -DLRF_RESOURCE_DIR=...
# 另需 -DANDROID_ABI=arm64-v8a|armeabi-v7a 和 -DLRF_API=26
set(CMAKE_SYSTEM_NAME Linux)
# try_compile 时 CMake 会重新读取本文件，需要把这些变量传进去
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ANDROID_ABI LRF_API LRF_NDK LRF_CLANG_DIR LRF_SYSROOT LRF_RESOURCE_DIR)

if (ANDROID_ABI STREQUAL "arm64-v8a")
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
    set(_triple aarch64-linux-android${LRF_API})
elseif (ANDROID_ABI STREQUAL "armeabi-v7a")
    set(CMAKE_SYSTEM_PROCESSOR armv7-a)
    set(_triple armv7a-linux-androideabi${LRF_API})
else ()
    message(FATAL_ERROR "unsupported ANDROID_ABI: ${ANDROID_ABI}")
endif ()

if (LRF_NDK)
    file(GLOB _prebuilt LIST_DIRECTORIES true "${LRF_NDK}/toolchains/llvm/prebuilt/*")
    list(GET _prebuilt 0 _prebuilt)
    set(LRF_CLANG_DIR ${_prebuilt}/bin)
    set(LRF_SYSROOT ${_prebuilt}/sysroot)
endif ()

set(CMAKE_C_COMPILER ${LRF_CLANG_DIR}/clang)
set(CMAKE_CXX_COMPILER ${LRF_CLANG_DIR}/clang++)
set(CMAKE_ASM_COMPILER ${LRF_CLANG_DIR}/clang)
set(CMAKE_C_COMPILER_TARGET ${_triple})
set(CMAKE_CXX_COMPILER_TARGET ${_triple})
set(CMAKE_ASM_COMPILER_TARGET ${_triple})
set(CMAKE_SYSROOT ${LRF_SYSROOT})

set(_extra "-rtlib=compiler-rt -unwindlib=libunwind")
if (LRF_RESOURCE_DIR)
    set(_extra "${_extra} -resource-dir=${LRF_RESOURCE_DIR}")
endif ()
set(CMAKE_C_FLAGS_INIT "${_extra}")
set(CMAKE_CXX_FLAGS_INIT "${_extra}")
set(CMAKE_ASM_FLAGS_INIT "${_extra}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld ${_extra}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld ${_extra}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
