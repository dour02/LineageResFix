package com.yomifix;

import de.robv.android.xposed.IXposedHookLoadPackage;
import de.robv.android.xposed.XC_MethodHook;
import de.robv.android.xposed.XposedBridge;
import de.robv.android.xposed.XposedHelpers;
import de.robv.android.xposed.callbacks.XC_LoadPackage;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collection;
import java.util.List;

/**
 * 在 Yo 语音（com.yy.yomi）的进程里，把 LineageOS 的系统资源包
 * /system/framework/org.lineageos.platform-res.apk 从资源列表中移除。
 *
 * 原因：该资源包固定占用 package id 0x3f，而 Yo 语音的频道插件
 * com.yy.mobile.plugin.dreamerchannel 也使用 0x3f。系统资源排在前面，
 * 导致频道页加载布局 0x3f070000 时拿到 Lineage 的资源，抛出
 * Resources$NotFoundException，App 随后自杀重启（表现为闪退）。
 *
 * 通用版：对 LSPosed 作用域里勾选的所有应用生效（各自进程内生效，不影响系统和未勾选的应用）。
 */
public class MainHook implements IXposedHookLoadPackage {

    private static final String TAG = "[YomiLineageFix] ";
    private static final String LINEAGE_RES = "org.lineageos.platform-res.apk";

    private static boolean sInstalled = false;

    private static Class<?> sAssetManager;
    private static Method sGetApkAssets;
    private static Method sSetApkAssets;

    @Override
    public void handleLoadPackage(XC_LoadPackage.LoadPackageParam lpparam) throws Throwable {
        // 每个进程只处理一次：只在宿主应用本身加载时执行
        if (!lpparam.isFirstApplication || "android".equals(lpparam.packageName)) {
            return;
        }
        synchronized (MainHook.class) {
            if (sInstalled) {
                return;
            }
            sInstalled = true;
        }
        log("loaded: " + lpparam.packageName + " / process " + lpparam.processName);

        try {
            sAssetManager = Class.forName("android.content.res.AssetManager");
            Class<?> apkAssetsArray = Class.forName("[Landroid.content.res.ApkAssets;");
            sGetApkAssets = sAssetManager.getDeclaredMethod("getApkAssets");
            sGetApkAssets.setAccessible(true);
            sSetApkAssets = sAssetManager.getDeclaredMethod("setApkAssets", apkAssetsArray, boolean.class);
            sSetApkAssets.setAccessible(true);
        } catch (Throwable t) {
            log("reflection init failed, module disabled");
            XposedBridge.log(t);
            return;
        }

        // 1. 修改进程内的系统资源列表（之后新建的 AssetManager 都不再包含 Lineage 资源）
        try {
            fixSystemAssets();
        } catch (Throwable t) {
            log("fixSystemAssets failed");
            XposedBridge.log(t);
        }

        // 2. 兜底：在本模块生效前已创建的 AssetManager，在被使用/扩展时再清理一次
        hookSafe("AssetManager$Builder.build", new Runnable() {
            @Override
            public void run() {
                try {
                    Class<?> builder = Class.forName("android.content.res.AssetManager$Builder");
                    XposedHelpers.findAndHookMethod(builder, "build", new XC_MethodHook() {
                        @Override
                        protected void afterHookedMethod(MethodHookParam param) {
                            cleanAssetManager(param.getResult(), "Builder.build");
                        }
                    });
                } catch (ClassNotFoundException e) {
                    throw new RuntimeException(e);
                }
            }
        });

        // 插件框架（Small）通过 addAssetPath 把插件资源加进 AssetManager
        hookSafe("AssetManager.addAssetPathInternal", new Runnable() {
            @Override
            public void run() {
                XposedHelpers.findAndHookMethod(sAssetManager, "addAssetPathInternal",
                        String.class, boolean.class, boolean.class, new XC_MethodHook() {
                            @Override
                            protected void beforeHookedMethod(MethodHookParam param) {
                                cleanAssetManager(param.thisObject, "addAssetPath " + param.args[0]);
                            }
                        });
            }
        });

        // 3. LineageOS 的相机代码会读取 Lineage 资源，资源被移除后这里会抛异常，兜住它
        hookCameraFallback("android.hardware.Camera", "shouldExposeAuxCamera");
        hookCameraFallback("android.hardware.camera2.utils.SurfaceUtils", "isPrivilegedApp");
    }

    private static void fixSystemAssets() throws Throwable {
        Field fSync = sAssetManager.getDeclaredField("sSync");
        fSync.setAccessible(true);
        Object lock = fSync.get(null);

        Field fArr = sAssetManager.getDeclaredField("sSystemApkAssets");
        Field fSet = sAssetManager.getDeclaredField("sSystemApkAssetsSet");
        Field fSys = sAssetManager.getDeclaredField("sSystem");
        fArr.setAccessible(true);
        fSet.setAccessible(true);
        fSys.setAccessible(true);

        // 确保系统资源已初始化（正常情况下在 zygote 中就已完成）
        Method getSystem = sAssetManager.getDeclaredMethod("getSystem");
        getSystem.setAccessible(true);
        getSystem.invoke(null);

        synchronized (lock) {
            Object[] arr = (Object[]) fArr.get(null);
            if (arr == null) {
                log("sSystemApkAssets is null");
                return;
            }
            List<Object> removed = new ArrayList<>();
            Object[] filtered = filter(arr, removed);
            if (removed.isEmpty()) {
                log("lineage res not found in system assets (" + arr.length + " entries), nothing to do");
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
                sSetApkAssets.invoke(sys, empty, true);
            }
            log("removed lineage res from system assets: " + arr.length + " -> " + filtered.length);
        }
    }

    private static void cleanAssetManager(Object am, String where) {
        if (am == null) {
            return;
        }
        try {
            Object[] arr = (Object[]) sGetApkAssets.invoke(am);
            if (arr == null || arr.length == 0) {
                return;
            }
            List<Object> removed = new ArrayList<>();
            Object[] filtered = filter(arr, removed);
            if (removed.isEmpty()) {
                return;
            }
            sSetApkAssets.invoke(am, filtered, true);
            log("cleaned AssetManager at " + where);
        } catch (Throwable t) {
            log("cleanAssetManager failed at " + where);
            XposedBridge.log(t);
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

    private static void hookCameraFallback(final String className, final String method) {
        hookSafe(className + "." + method, new Runnable() {
            @Override
            public void run() {
                try {
                    Class<?> c = Class.forName(className);
                    XposedHelpers.findAndHookMethod(c, method, new XC_MethodHook() {
                        @Override
                        protected void afterHookedMethod(MethodHookParam param) {
                            if (param.hasThrowable()) {
                                // 读取 Lineage 相机配置失败：按普通第三方应用处理
                                param.setResult(Boolean.FALSE);
                            }
                        }
                    });
                } catch (ClassNotFoundException e) {
                    throw new RuntimeException(e);
                }
            }
        });
    }

    private static void hookSafe(String name, Runnable r) {
        try {
            r.run();
        } catch (Throwable t) {
            // 非 LineageOS 系统上这些方法可能不存在，忽略即可
            log("skip hook " + name + ": " + t);
        }
    }

    private static void log(String msg) {
        XposedBridge.log(TAG + msg);
    }
}
