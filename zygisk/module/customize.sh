# shellcheck disable=SC2034
SKIPUNZIP=0

ui_print "- LineageResFix (Zygisk)"

if [ ! -f /system/framework/org.lineageos.platform-res.apk ]; then
  ui_print "! 未检测到 org.lineageos.platform-res.apk"
  ui_print "! 当前系统可能不是 LineageOS 系，本模块不会有任何效果"
fi

if [ "$API" -lt 28 ]; then
  abort "! 需要 Android 9（API 28）以上"
fi

case "$ARCH" in
  arm64|arm) ;;
  *) abort "! 不支持的架构：$ARCH" ;;
esac

# Zygisk 检查
if [ "$KSU" = "true" ] || [ "$APATCH" = "true" ]; then
  ui_print "- KernelSU/APatch：需要已安装 ZygiskNext 或 ReZygisk 等 Zygisk 实现"
elif [ -n "$MAGISK_VER_CODE" ]; then
  if [ "$MAGISK_VER_CODE" -lt 26000 ]; then
    abort "! 需要 Magisk 26.0 以上（Zygisk API v4）"
  fi
  ui_print "- Magisk：请确认已在设置中开启 Zygisk"
fi

# 升级时保留用户的 apps.txt
OLD=/data/adb/modules/lineageresfix
if [ -f "$OLD/apps.txt" ]; then
  ui_print "- 保留原有的 apps.txt"
  cp -f "$OLD/apps.txt" "$MODPATH/apps.txt"
fi
if [ -f "$OLD/disable_camera_hook" ]; then
  touch "$MODPATH/disable_camera_hook"
fi

# 32 位设备删掉用不到的 64 位库
if [ "$ARCH" = "arm" ]; then
  rm -f "$MODPATH/zygisk/arm64-v8a.so"
fi

set_perm_recursive "$MODPATH" 0 0 0755 0644
ui_print "- 当前生效的应用："
grep -v '^[[:space:]]*#' "$MODPATH/apps.txt" | grep -v '^[[:space:]]*$' | while read -r p; do ui_print "    $p"; done
ui_print "- 安装完成，重启后生效"
