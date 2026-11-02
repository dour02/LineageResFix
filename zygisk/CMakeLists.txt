cmake_minimum_required(VERSION 3.22)
project(lineageresfix C CXX ASM)

# 由 build.sh 传入：ANDROID_ABI（arm64-v8a / armeabi-v7a）、LRF_GEN_DIR（生成的 callback_dex.h 所在目录）
if (NOT ANDROID_ABI)
    message(FATAL_ERROR "ANDROID_ABI is required")
endif ()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# 不把本机路径写进产物
add_compile_options(-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=.)

set(TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
set(COMMON_FLAGS -Os -ffunction-sections -fdata-sections -fvisibility=hidden -fvisibility-inlines-hidden)

# ---------------- xDL（MIT）：在 libart.so 中查找符号（含 .symtab / .gnu_debugdata） ----------------
set(XDL ${TP}/xdl/xdl/src/main/cpp)
file(GLOB XDL_SRC ${XDL}/*.c)
add_library(xdl_static STATIC ${XDL_SRC})
target_include_directories(xdl_static PUBLIC ${XDL}/include PRIVATE ${XDL})
target_compile_options(xdl_static PRIVATE ${COMMON_FLAGS} -std=gnu11 -Wno-everything)

# ---------------- Dobby（Apache-2.0）：inline hook，供 LSPlant 使用 ----------------
set(DOBBY_GENERATE_SHARED OFF CACHE BOOL "" FORCE)
set(DOBBY_DEBUG OFF CACHE BOOL "" FORCE)
set(Plugin.SymbolResolver OFF CACHE BOOL "" FORCE)
set(Plugin.ImportTableReplace OFF CACHE BOOL "" FORCE)
set(Plugin.Android.BionicLinkerUtil OFF CACHE BOOL "" FORCE)
# 工具链用的是通用 Linux 平台；让 Dobby 走 Android 分支（否则它会强加 --target=*-linux-gnu）
set(_lrf_saved_system_name ${CMAKE_SYSTEM_NAME})
set(CMAKE_SYSTEM_NAME Android)
add_subdirectory(${TP}/dobby ${CMAKE_BINARY_DIR}/dobby EXCLUDE_FROM_ALL)
set(CMAKE_SYSTEM_NAME ${_lrf_saved_system_name})
target_compile_options(dobby PRIVATE -fvisibility=hidden -Wno-everything)
if (ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(dobby PRIVATE -marm)   # Dobby 的 ARM32 部分要求 ARM 模式
endif ()

# ---------------- DexBuilder（LSPlant 依赖，Apache-2.0） ----------------
set(LP ${TP}/lsplant/lsplant/src/main/jni)
set(DB ${LP}/external/dex_builder)
add_library(dex_builder_static STATIC
        ${DB}/dex_builder.cc
        ${DB}/dex_helper.cc
        ${DB}/slicer/reader.cc
        ${DB}/slicer/writer.cc
        ${DB}/slicer/dex_ir.cc
        ${DB}/slicer/common.cc
        ${DB}/slicer/dex_format.cc
        ${DB}/slicer/dex_utf8.cc
        ${DB}/slicer/dex_bytecode.cc
        ${DB}/slicer/sha1.cpp)
target_include_directories(dex_builder_static PUBLIC ${DB}/include ${DB}/external/parallel_hashmap)
target_compile_options(dex_builder_static PRIVATE ${COMMON_FLAGS} -Wno-everything)
target_link_libraries(dex_builder_static PUBLIC z log)

# ---------------- LSPlant（LGPL-3.0）：Java 方法 hook ----------------
add_library(lsplant_static STATIC ${LP}/lsplant.cc)
target_include_directories(lsplant_static PUBLIC ${LP}/include PRIVATE ${LP})
target_compile_options(lsplant_static PRIVATE ${COMMON_FLAGS} -Wno-everything)
target_link_libraries(lsplant_static PRIVATE dex_builder_static PUBLIC log)

# ---------------- 模块本体 ----------------
add_library(lineageresfix SHARED
        src/main.cpp
        src/asset_fix.cpp
        src/camera_hook.cpp
        src/elf_symbols.cpp)
target_include_directories(lineageresfix PRIVATE src ${LRF_GEN_DIR})
target_compile_options(lineageresfix PRIVATE ${COMMON_FLAGS} -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(lineageresfix PRIVATE lsplant_static dex_builder_static dobby xdl_static log z)
target_link_options(lineageresfix PRIVATE
        -static-libstdc++
        -Wl,--gc-sections
        -Wl,--exclude-libs,ALL
        -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map
        -Wl,-z,max-page-size=16384
        -Wl,--build-id=sha1
        -Wl,--strip-all)
