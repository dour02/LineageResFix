#!/usr/bin/env bash
# 构建 LineageResFix LSPosed 模块
# 依赖：JDK 11+、curl、unzip。首次运行会从 GitHub 下载 apktool / dex2jar / jadx（用其中的 apksig 签名）。
# 签名密钥：默认 build/key.jks（不存在则自动生成）。如需与已安装版本保持同一签名，
# 设置 KEYSTORE=/path/to/key.jks KEYSTORE_PASS=xxx KEY_ALIAS=xxx
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(pwd); BIN=$ROOT/tools/bin; OUT=$ROOT/build
mkdir -p "$BIN" "$OUT"

APKTOOL_VER=2.9.3; D2J_VER=2.4; JADX_VER=1.5.0
[ -f "$BIN/apktool.jar" ] || curl -fsSL -o "$BIN/apktool.jar" "https://github.com/iBotPeaches/Apktool/releases/download/v$APKTOOL_VER/apktool_$APKTOOL_VER.jar"
if [ ! -d "$BIN/dex-tools-v$D2J_VER" ]; then
  curl -fsSL -o "$BIN/d2j.zip" "https://github.com/pxb1988/dex2jar/releases/download/v$D2J_VER/dex-tools-v$D2J_VER.zip"
  unzip -q -o "$BIN/d2j.zip" -d "$BIN"; chmod +x "$BIN"/dex-tools-v$D2J_VER/*.sh "$BIN"/dex-tools-v$D2J_VER/bin/* 2>/dev/null || true
fi
if [ ! -f "$BIN/jadx/lib/jadx-$JADX_VER-all.jar" ]; then
  curl -fsSL -o "$BIN/jadx.zip" "https://github.com/skylot/jadx/releases/download/v$JADX_VER/jadx-$JADX_VER.zip"
  unzip -q -o "$BIN/jadx.zip" -d "$BIN/jadx"
fi
APKSIG="$BIN/jadx/lib/jadx-$JADX_VER-all.jar"

KEYSTORE=${KEYSTORE:-$OUT/key.jks}; KEYSTORE_PASS=${KEYSTORE_PASS:-changeit}; KEY_ALIAS=${KEY_ALIAS:-lineageresfix}
if [ ! -f "$KEYSTORE" ]; then
  keytool -genkeypair -keystore "$KEYSTORE" -storetype PKCS12 -storepass "$KEYSTORE_PASS" -keypass "$KEYSTORE_PASS" \
    -alias "$KEY_ALIAS" -keyalg RSA -keysize 2048 -validity 36500 -dname "CN=LineageResFix"
fi

echo "[1/4] 编译 Java"
rm -rf "$OUT/stubs" "$OUT/classes" "$OUT/signer"; mkdir -p "$OUT/stubs" "$OUT/classes" "$OUT/signer"
javac --release 8 -Xlint:-options -d "$OUT/stubs" $(find stubs -name '*.java')
javac --release 8 -Xlint:-options -cp "$OUT/stubs" -d "$OUT/classes" $(find src -name '*.java')
(cd "$OUT/classes" && jar cf "$OUT/mod.jar" .)

echo "[2/4] 转换为 dex（Xposed API 仅用于编译，不打包）"
"$BIN/dex-tools-v$D2J_VER/d2j-jar2dex.sh" -f -o apk/classes.dex "$OUT/mod.jar"

echo "[3/4] 打包 APK"
java -jar "$BIN/apktool.jar" b apk -o "$OUT/unsigned.apk"

echo "[4/4] 签名（v2+v3）"
javac -proc:none -cp "$APKSIG" -d "$OUT/signer" tools/signer/*.java
java -cp "$APKSIG:$OUT/signer" Sign "$KEYSTORE" "$KEYSTORE_PASS" "$KEY_ALIAS" "$OUT/unsigned.apk" "$OUT/LineageResFix.apk"
java -cp "$APKSIG:$OUT/signer" Verify "$OUT/LineageResFix.apk"
rm -f apk/classes.dex
echo "完成：$OUT/LineageResFix.apk"
