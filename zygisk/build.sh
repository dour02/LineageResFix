#!/usr/bin/env bash
# 构建 LineageResFix Zygisk 模块（Magisk / KernelSU / APatch 刷入包）
#
# 工具链（二选一）：
#   1. 完整 Android NDK：设置 ANDROID_NDK_HOME（GitHub Actions 的 ubuntu 镜像自带）
#   2. 宿主 clang + NDK sysroot：设置 LRF_SYSROOT=<ndk>/toolchains/llvm/prebuilt/<host>/sysroot
#      和 LRF_RESOURCE_DIR=<ndk>/toolchains/llvm/prebuilt/<host>/lib/clang/<ver>
# 其他依赖：cmake ≥ 3.22、ninja、JDK 11+、python3、git、curl、unzip、zip
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(pwd)
TP=$ROOT/third_party
OUT=$ROOT/out
GEN=$OUT/gen
API=28
VERSION=$(grep '^version=' module/module.prop | cut -d= -f2)

# ---------- 依赖（固定版本） ----------
LSPLANT_TAG=v6.4
DEXBUILDER_COMMIT=9d57844a301077abf4c29e061b2458c56a363c8f   # LSPlant v6.4 的子模块版本
DOBBY_COMMIT=c1da0315d7a2069bde2ab432e45d4ab6df91237a     # LSPosed/Dobby
XDL_TAG=v2.4.0
D2J_VER=2.4

mkdir -p "$TP" "$OUT" "$GEN"
if [ ! -f "$TP/lsplant/lsplant/src/main/jni/lsplant.cc" ]; then
  rm -rf "$TP/lsplant"
  git clone -q --depth 1 --branch "$LSPLANT_TAG" https://github.com/LSPosed/LSPlant "$TP/lsplant"
  DB="$TP/lsplant/lsplant/src/main/jni/external/dex_builder"
  rm -rf "$DB"
  git clone -q https://github.com/LSPosed/DexBuilder "$DB"
  git -C "$DB" checkout -q "$DEXBUILDER_COMMIT"
  git -C "$DB" submodule update -q --init --depth 1
fi
if [ ! -f "$TP/dobby/CMakeLists.txt" ]; then
  rm -rf "$TP/dobby"
  git clone -q https://github.com/LSPosed/Dobby "$TP/dobby"
  git -C "$TP/dobby" checkout -q "$DOBBY_COMMIT"
fi
if [ ! -f "$TP/xdl/xdl/src/main/cpp/xdl.c" ]; then
  rm -rf "$TP/xdl"
  git clone -q --depth 1 --branch "$XDL_TAG" https://github.com/hexhacking/xDL "$TP/xdl"
fi
if [ ! -d "$TP/dex-tools-v$D2J_VER" ]; then
  curl -fsSL -o "$TP/d2j.zip" "https://github.com/pxb1988/dex2jar/releases/download/v$D2J_VER/dex-tools-v$D2J_VER.zip"
  unzip -q -o "$TP/d2j.zip" -d "$TP"
  chmod +x "$TP"/dex-tools-v$D2J_VER/*.sh
fi

# ---------- Java 回调类 -> dex -> C 头文件 ----------
echo "[1/3] 编译 Java 回调类"
rm -rf "$OUT/java" && mkdir -p "$OUT/java"
javac --release 8 -Xlint:-options -d "$OUT/java" $(find java -name '*.java')
(cd "$OUT/java" && jar cf "$OUT/callback.jar" .)
"$TP/dex-tools-v$D2J_VER/d2j-jar2dex.sh" -f -o "$OUT/callback.dex" "$OUT/callback.jar" >/dev/null
python3 - "$OUT/callback.dex" "$GEN/callback_dex.h" <<'PY'
import sys
data = open(sys.argv[1], 'rb').read()
lines = [', '.join('0x%02x' % b for b in data[i:i + 16]) for i in range(0, len(data), 16)]
with open(sys.argv[2], 'w') as f:
    f.write('#pragma once\n#include <cstddef>\n')
    f.write('alignas(8) static const unsigned char kCallbackDex[] = {\n  ' + ',\n  '.join(lines) + '\n};\n')
    f.write('static const size_t kCallbackDexSize = %d;\n' % len(data))
PY

# ---------- 原生库 ----------
echo "[2/3] 编译原生库"
TC_ARGS=()
NDK_DIR=${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:-}}
if [ -n "${LRF_SYSROOT:-}" ]; then
  TC_ARGS+=(-DLRF_CLANG_DIR="$(dirname "$(command -v clang)")" -DLRF_SYSROOT="$LRF_SYSROOT")
  [ -n "${LRF_RESOURCE_DIR:-}" ] && TC_ARGS+=(-DLRF_RESOURCE_DIR="$LRF_RESOURCE_DIR")
elif [ -n "$NDK_DIR" ] && [ -d "$NDK_DIR/toolchains/llvm/prebuilt" ]; then
  TC_ARGS+=(-DLRF_NDK="$NDK_DIR")
else
  echo "未找到工具链：请设置 ANDROID_NDK_HOME，或 LRF_SYSROOT/LRF_RESOURCE_DIR" >&2
  exit 1
fi

STAGE=$OUT/stage
rm -rf "$STAGE" && cp -r module "$STAGE" && mkdir -p "$STAGE/zygisk"
for ABI in arm64-v8a armeabi-v7a; do
  B=$OUT/cmake-$ABI
  cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/android-cross.cmake" \
    -DANDROID_ABI=$ABI -DLRF_API=$API -DLRF_GEN_DIR="$GEN" "${TC_ARGS[@]}" >/dev/null
  cmake --build "$B" --target lineageresfix
  cp "$B/liblineageresfix.so" "$STAGE/zygisk/$ABI.so"
done

# ---------- 打包 ----------
echo "[3/3] 打包刷入包"
ZIP=$OUT/LineageResFix-Zygisk-$VERSION.zip
rm -f "$ZIP"
(cd "$STAGE" && zip -qr9 "$ZIP" .)
echo "完成：$ZIP"
