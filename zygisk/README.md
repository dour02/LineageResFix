# LineageResFix — Zygisk 版

功能和 LSPosed 版相同，但**不需要 LSPosed**，作为 Magisk / KernelSU / APatch 模块刷入。

- 从目标应用进程的系统资源列表中移除 `org.lineageos.platform-res.apk`（package id 0x3f），修复插件化 App 因资源 ID 0x3f 冲突导致的闪退；
- 让 LineageOS 的 `Camera.shouldExposeAuxCamera()` 和 `SurfaceUtils.isPrivilegedApp()` 直接返回 `false`。这两个方法会读取 Lineage 资源，不处理的话，资源移除后 App 一枚举摄像头就会崩溃。

## 环境要求

- Android 9（API 28）及以上，arm64-v8a 或 armeabi-v7a；
- LineageOS 或带 lineage-sdk 的衍生 ROM（crDroid、/e/OS 等）；
- 以下任意一种 Zygisk 环境（模块使用 Zygisk API v4）：
  - Magisk 26.0 及以上，并在设置中开启 Zygisk；
  - KernelSU / KernelSU Next / APatch，并安装 ZygiskNext 或 ReZygisk。

## 使用

1. 在 Magisk / KernelSU 管理器中刷入 `LineageResFix-Zygisk-*.zip`，然后重启；
2. 需要修复的应用写在 `/data/adb/modules/lineageresfix/apps.txt`，每行一个包名，默认只有 `com.yy.yomi`；
3. 修改 `apps.txt` 后**强行停止**对应应用即可生效，不需要重启；
4. 查看日志：

   ```
   adb logcat -s LineageResFix
   ```

   正常输出：

   ```
   LineageResFix: enabled for com.yy.yomi
   LineageResFix: removed lineage res from system assets: N -> N-1
   LineageResFix: hooked android/hardware/Camera.shouldExposeAuxCamera -> false
   LineageResFix: hooked android/hardware/camera2/utils/SurfaceUtils.isPrivilegedApp -> false
   ```

升级模块时会保留原有的 `apps.txt`。

### 关闭相机兼容

如果相机兼容 hook 引起问题，可以在模块目录下创建一个空文件 `disable_camera_hook`：

```
su -c touch /data/adb/modules/lineageresfix/disable_camera_hook
```

关闭后核心修复照常生效，但目标应用一用摄像头就可能崩溃。

## ⚠️ 注意

- **不要把系统应用写进 apps.txt**（设置、系统界面、LineageParts 等），它们依赖 Lineage 资源；
- 不要同时启用 LSPosed 版和 Zygisk 版去修复同一个应用。同时启用不会出错，但没有必要；
- 相机兼容的代价是：目标应用最多只能看到前后两个摄像头。

## 实现

| 组件 | 作用 | 许可证 |
|---|---|---|
| `src/main.cpp` | Zygisk 入口：在 `preAppSpecialize` 通过 root 伴生进程（companion）查询 apps.txt，不在列表中的进程立即卸载本库。不直接用 `getModuleDir()`，因为部分 SELinux 策略（如 KernelSU + ZygiskNext）不允许 zygote 读取模块目录 | — |
| `src/asset_fix.cpp` | 在 `postAppSpecialize` 中通过 JNI 修改 `AssetManager.sSystemApkAssets` / `sSystemApkAssetsSet` / `sSystem`。此时 App 尚未 bindApplication，也不受隐藏 API 限制 | — |
| `src/camera_hook.cpp` | 用 LSPlant 替换两个相机方法，回调类 `java/.../ReturnFalse.java` 编译为 dex 后嵌入 so | — |
| `src/elf_symbols.cpp` | 按前缀查找 libart 符号（含 `.gnu_debugdata`），供 LSPlant 使用 | — |
| [LSPlant](https://github.com/LSPosed/LSPlant) v6.4 | Java 方法 hook（支持 Android 5～15） | LGPL-3.0 |
| [Dobby](https://github.com/LSPosed/Dobby) | inline hook | Apache-2.0 |
| [xDL](https://github.com/hexhacking/xDL) v2.4.0 | libart 符号解析 | MIT |
| Zygisk API 头文件 v4 | — | 0BSD |

核心修复不依赖 LSPlant。如果系统版本太新，导致 LSPlant 初始化失败，日志会提示 `camera compatibility hooks disabled; core fix still active`，资源修复仍然有效。

## 构建

依赖：cmake ≥ 3.22、ninja、JDK 11+、python3、git、curl、unzip、zip，以及一套工具链（二选一）：

```bash
# 1. 完整 Android NDK
ANDROID_NDK_HOME=/path/to/ndk ./build.sh

# 2. 宿主 clang + NDK sysroot（本仓库最初就是这样构建并验证的）
LRF_SYSROOT=<ndk>/toolchains/llvm/prebuilt/<host>/sysroot \
LRF_RESOURCE_DIR=<ndk>/toolchains/llvm/prebuilt/<host>/lib/clang/<ver> \
./build.sh
```

产物：`out/LineageResFix-Zygisk-<version>.zip`。脚本首次运行会把固定版本的第三方源码拉取到 `third_party/`。

GitHub Actions（`.github/workflows/zygisk.yml`）会在 `zygisk/` 目录有改动时自动构建；推送 `zygisk-v*` 或 `v*` 标签时，会把刷入包发布到 Release。
