# LineageResFix

一个 Xposed 模块（**libxposed 现代 API，minApiVersion 101 / targetApiVersion 102**），修复插件化 App 在 LineageOS（及其衍生系统）上因**资源 ID 0x3f 冲突**导致的闪退。

> 需要支持 libxposed API 101/102 的框架（如新版 LSPosed）。
> 只支持旧版 `de.robv.android.xposed` API（82~93）的框架，请使用 `v2.0` 标签对应的旧版本。
>
> **不想装 LSPosed？** 还有 Magisk / KernelSU / APatch 可直接刷入的 **Zygisk 版**，见 [`zygisk/`](zygisk/README.md)。

最初用于修复 **Yo语音（com.yy.yomi）进频道闪退**。

## 问题原因

- LineageOS 的系统资源包 `/system/framework/org.lineageos.platform-res.apk` 固定使用 package id **0x3f**（见 lineage-sdk `Android.bp` 中的 `--package-id 63`），并在 zygote 中被加入每个应用进程的系统资源列表。
- 部分国内 App 使用插件化框架，会给插件分配非 0x7f 的 package id。例如 Yo语音的频道插件 `com.yy.mobile.plugin.dreamerchannel` 使用的正好也是 0x3f。
- 系统资源排在前面，插件加载自己的布局（如 `0x3f070000`）时拿到的是 Lineage 的资源，抛出：

  ```
  android.content.res.Resources$NotFoundException: Resource ID #0x3f070000 type #0x10 is not valid
  ```

- App 内部的异常拦截器捕获后调用 `System.exit(0)` 自我重启，表现为「闪退」（`dumpsys activity exit-info` 显示 `EXIT_SELF`，logcat 中没有 FATAL）。

MIUI、ColorOS、HarmonyOS 等国产 ROM 没有 0x3f 的系统资源包，所以不受影响。

## 模块做了什么

只在**作用域内**应用的进程中（`onModuleLoaded` 时执行，系统服务进程直接跳过）：

1. 从 `AssetManager.sSystemApkAssets` / `sSystemApkAssetsSet` / `sSystem` 中移除 `org.lineageos.platform-res.apk`，之后新建的 AssetManager 都不再包含它；
2. 兜底：通过 `hook(...).intercept(...)` 拦截 `AssetManager$Builder.build` 和 `AssetManager.addAssetPathInternal`，在模块生效前已创建的 AssetManager 中若仍含该资源包，再清理一次；
3. LineageOS 的 `Camera.shouldExposeAuxCamera` 和 `SurfaceUtils.isPrivilegedApp` 会读取 Lineage 资源，资源被移除后若抛异常，按普通第三方应用处理（返回 `false`）。

系统和未勾选的应用不受影响。

## 适用范围

先抓日志确认是同一个问题再使用：

- 闪退堆栈为 `Resources$NotFoundException`，且资源 ID 以 **`0x3f`** 开头；
- 系统为 LineageOS 或带 lineage-sdk 的衍生 ROM（crDroid、/e/OS 等）。

插件化 App 自己拦截异常后重启时，logcat 里可能看不到崩溃。可以检查 App 外部缓存目录里的崩溃文件，例如 Yo语音的 `/sdcard/Android/data/com.yy.yomi/cache/crash/*.dmp`。

已测试：LineageOS 20（Android 13）+ LSPosed，Yo语音 1.19.1。

## 使用

1. 安装 APK（构建产物，或 Releases 中的文件）；
2. 在 LSPosed 管理器中启用模块。默认作用域是 Yo语音（`META-INF/xposed/scope.list`），可以再**勾选其他出问题的第三方 App**；
3. 强行停止该 App 后重新打开；
4. 在 LSPosed 日志中搜索 `LineageResFix` 确认生效：

   ```
   LineageResFix: loaded (process com.yy.yomi)
   LineageResFix: removed lineage res from system assets: N -> N-1
   ```

## ⚠️ 注意

- **不要勾选「系统框架」、设置、系统界面、LineageParts 等系统应用**：它们依赖 Lineage 资源，勾选后会崩溃。
- 作用域内的 App 在使用旧版 Camera API 时最多只暴露前后 2 个摄像头。

## 构建

需要 JDK 11+、curl、unzip。不需要 Android SDK 和 Gradle：

```bash
./build.sh
# 产物：build/LineageResFix.apk
```

脚本首次运行会从 GitHub 下载 apktool、dex2jar 和 jadx（借用其中的 apksig 签名）。`stubs/` 中的 Xposed API 只用于编译，不会打进 APK。

如需与已安装版本保持同一签名以便覆盖安装：

```bash
KEYSTORE=/path/to/key.jks KEYSTORE_PASS=xxx KEY_ALIAS=xxx ./build.sh
```

签名密钥不在仓库里（`.gitignore` 已排除 `*.jks`），请自行保管。

### GitHub Actions 自动构建

`.github/workflows/build.yml` 会在以下情况自动构建：

- 推送到 `main` 或提交 PR：构建 APK，在 Actions 运行页面的 **Artifacts** 中下载；
- 推送 `v*` 标签（如 `git tag v2.0 && git push origin v2.0`）：构建后自动创建 Release 并附上 APK；
- Actions 页面手动点 **Run workflow**。

要让自动构建的 APK 和已安装版本签名一致（才能覆盖安装），在仓库 **Settings → Secrets and variables → Actions** 中添加：

| Secret | 内容 |
|---|---|
| `KEYSTORE_BASE64` | `base64 -w0 key.jks` 的输出（macOS：`base64 -i key.jks`） |
| `KEYSTORE_PASS` | 密钥库密码 |
| `KEY_ALIAS` | 密钥别名 |

未配置时会用临时生成的密钥签名，这样的 APK 无法覆盖安装已有版本。

## 目录

```
src/com/yomifix/MainModule.java  模块代码（继承 io.github.libxposed.api.XposedModule）
stubs/                           libxposed API 编译占位类（不打包）
apk/                             AndroidManifest、资源、META-INF/xposed、apktool.yml
tools/signer/                   基于 apksig 的签名/校验工具
build.sh                        构建脚本
```
