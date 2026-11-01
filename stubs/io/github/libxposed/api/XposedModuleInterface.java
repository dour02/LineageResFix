package io.github.libxposed.api;

/** 编译期占位。 */
public interface XposedModuleInterface {
    interface ModuleLoadedParam {
        boolean isSystemServer();
        String getProcessName();
    }

    interface PackageLoadedParam {
        String getPackageName();
        boolean isFirstPackage();
    }

    default void onModuleLoaded(ModuleLoadedParam param) {}

    default void onPackageLoaded(PackageLoadedParam param) {}
}
