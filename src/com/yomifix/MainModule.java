package com.yomifix;

import io.github.libxposed.api.XposedInterface;
import io.github.libxposed.api.XposedModule;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collection;
import java.util.List;

/**
 * LineageResFix（libxposed 现代 API，minApiVersion 101 / targetApiVersion 102）。
 *
 * 在作用域内应用的进程里，把 LineageOS 的系统资源包
 * /system/framework/org.lineageos.platform-res.apk 从资源列表中移除。
 *
 * 原因：该资源包固定占用 package id 0x3f。部分插件化 App（如 Yo语音的频道插件
 * com.yy.mobile.plugin.dreamerchannel）也使用 0x3f，系统资源排在前面，插件加载
 * 自己的布局时拿到 Lineage 的资源，抛出 Resources$NotFoundException 后 App 自杀重启。
 *
 * 框架只会把模块注入作用域内应用的进程，因此不需要再按包名过滤。
 */
public class MainModule extends XposedModule {

    private static final String TAG = "LineageResFix";
    private static final String LINEAGE_RES = "org.lineageos.platform-res.apk";

    // android.util.Log 的优先级常量
    private static final int INFO = 4;
    private static final int WARN = 5;
    private static final int ERROR = 6;

    private Class<?> mAssetManager;
    private Method mGetApkAssets;
    private Method mSetApkAssets;
    private boolean mInstalled;

    @Override
    public void onModuleLoaded(ModuleLoadedParam param) {
        if (param.isSystemServer()) {
            return;
        }
        install("process " + param.getProcessName());
    }

    @Override
    public void onPackageLoaded(PackageLoadedParam param) {
        // 正常情况下 onModuleLoaded 已经完成；这里作为兜底，并记录宿主包名
        if (param.isFirstPackage()) {
            install("package " + param.getPackageName());
        }
    }

    private synchronized void install(String where) {
        if (mInstalled) {
            return;
        }
        mInstalled = true;
        log(INFO, TAG, "loaded (" + where + ")");

        try {
            mAssetManager = Class.forName("android.content.res.AssetManager");
            Class<?> apkAssetsArray = Class.forName("[Landroid.content.res.ApkAssets;");
            mGetApkAssets = mAssetManager.getDeclaredMethod("getApkAssets");
            mGetApkAssets.setAccessible(true);
            mSetApkAssets = mAssetManager.getDeclaredMethod("setApkAssets", apkAssetsArray, boolean.class);
            mSetApkAssets.setAccessible(true);
        } catch (Throwable t) {
            log(ERROR, TAG, "reflection init failed, module disabled", t);
            return;
        }

        // 1. 修改进程内的系统资源列表（之后新建的 AssetManager 都不再包含 Lineage 资源）
        try {
            fixSystemAssets();
        } catch (Throwable t) {
            log(ERROR, TAG, "fixSystemAssets failed", t);
        }

        // 2. 兜底：模块生效前已创建的 AssetManager，在新建/扩展时再清理一次
        try {
            Class<?> builder = Class.forName("android.content.res.AssetManager$Builder");
            hook(builder.getDeclaredMethod("build")).intercept(new XposedInterface.Hooker() {
                @Override
                public Object intercept(XposedInterface.Chain chain) throws Throwable {
                    Object result = chain.proceed();
                    cleanAssetManager(result, "Builder.build");
                    return result;
                }
            });
        } catch (Throwable t) {
            log(WARN, TAG, "skip hook AssetManager$Builder.build: " + t);
        }

        // 插件框架（如 Small）通过 addAssetPath 把插件资源加进 AssetManager
        try {
            Method m = mAssetManager.getDeclaredMethod("addAssetPathInternal",
                    String.class, boolean.class, boolean.class);
            hook(m).intercept(new XposedInterface.Hooker() {
                @Override
                public Object intercept(XposedInterface.Chain chain) throws Throwable {
                    cleanAssetManager(chain.getThisObject(), "addAssetPath " + chain.getArg(0));
                    return chain.proceed();
                }
            });
        } catch (Throwable t) {
            log(WARN, TAG, "skip hook AssetManager.addAssetPathInternal: " + t);
        }

        // 3. LineageOS 的相机代码会读取 Lineage 资源，资源被移除后这里会抛异常，兜住它
        hookCameraFallback("android.hardware.Camera", "shouldExposeAuxCamera");
        hookCameraFallback("android.hardware.camera2.utils.SurfaceUtils", "isPrivilegedApp");
    }

    private void fixSystemAssets() throws Throwable {
        Field fSync = mAssetManager.getDeclaredField("sSync");
        fSync.setAccessible(true);
        Object lock = fSync.get(null);

        Field fArr = mAssetManager.getDeclaredField("sSystemApkAssets");
        Field fSet = mAssetManager.getDeclaredField("sSystemApkAssetsSet");
        Field fSys = mAssetManager.getDeclaredField("sSystem");
        fArr.setAccessible(true);
        fSet.setAccessible(true);
        fSys.setAccessible(true);

        // 确保系统资源已初始化（正常情况下在 zygote 中就已完成）
        Method getSystem = mAssetManager.getDeclaredMethod("getSystem");
        getSystem.setAccessible(true);
        getSystem.invoke(null);

        synchronized (lock) {
            Object[] arr = (Object[]) fArr.get(null);
            if (arr == null) {
                log(WARN, TAG, "sSystemApkAssets is null");
                return;
            }
            List<Object> removed = new ArrayList<>();
            Object[] filtered = filter(arr, removed);
            if (removed.isEmpty()) {
                log(INFO, TAG, "lineage res not found in system assets (" + arr.length
                        + " entries), nothing to do");
                return;
            }
            fArr.set(null, filtered);

            Object set = fSet.get(null);
            if (set instanceof Collection) {
                ((Collection<?>) set).removeAll(removed);
            }

            Object sys = fSys.get(null);
            if (sys != null) {
                // setApkAssets 会以（已过滤的）sSystemApkAssets 为基础重建列表
                Object empty = Array.newInstance(arr.getClass().getComponentType(), 0);
                mSetApkAssets.invoke(sys, empty, true);
            }
            log(INFO, TAG, "removed lineage res from system assets: " + arr.length + " -> " + filtered.length);
        }
    }

    private void cleanAssetManager(Object am, String where) {
        if (am == null || mGetApkAssets == null) {
            return;
        }
        try {
            Object[] arr = (Object[]) mGetApkAssets.invoke(am);
            if (arr == null || arr.length == 0) {
                return;
            }
            List<Object> removed = new ArrayList<>();
            Object[] filtered = filter(arr, removed);
            if (removed.isEmpty()) {
                return;
            }
            mSetApkAssets.invoke(am, filtered, true);
            log(INFO, TAG, "cleaned AssetManager at " + where);
        } catch (Throwable t) {
            log(ERROR, TAG, "cleanAssetManager failed at " + where, t);
        }
    }

    private static Object[] filter(Object[] arr, List<Object> removed) {
        List<Object> keep = new ArrayList<>(arr.length);
        for (Object a : arr) {
            if (isLineage(a)) {
                removed.add(a);
            } else {
                keep.add(a);
            }
        }
        Object[] out = (Object[]) Array.newInstance(arr.getClass().getComponentType(), keep.size());
        return keep.toArray(out);
    }

    private static boolean isLineage(Object apkAssets) {
        if (apkAssets == null) {
            return false;
        }
        String path = null;
        try {
            Method m = apkAssets.getClass().getDeclaredMethod("getAssetPath");
            m.setAccessible(true);
            path = (String) m.invoke(apkAssets);
        } catch (Throwable ignored) {
        }
        if (path == null) {
            path = String.valueOf(apkAssets);
        }
        return path.contains(LINEAGE_RES);
    }

    private void hookCameraFallback(String className, String methodName) {
        try {
            Method m = Class.forName(className).getDeclaredMethod(methodName);
            hook(m).intercept(new XposedInterface.Hooker() {
                @Override
                public Object intercept(XposedInterface.Chain chain) {
                    try {
                        return chain.proceed();
                    } catch (Throwable t) {
                        // 读取 Lineage 相机配置失败：按普通第三方应用处理
                        return Boolean.FALSE;
                    }
                }
            });
        } catch (Throwable t) {
            // 非 LineageOS 系统上这些方法可能不存在，忽略即可
            log(WARN, TAG, "skip hook " + className + "." + methodName + ": " + t);
        }
    }
}
