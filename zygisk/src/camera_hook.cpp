// 相机兼容：LineageOS 的 Camera.shouldExposeAuxCamera() / SurfaceUtils.isPrivilegedApp()
// 会读取 Lineage 资源。资源被移除后它们会抛异常（CameraManager 枚举摄像头时也会调用前者），
// 所以用 LSPlant 把它们替换成直接返回 false。
//
// LSPlant 需要：inline hook（Dobby 提供）、libart 符号解析（xDL，支持 .dynsym、.symtab
// 与 .gnu_debugdata），以及一个前缀解析器（ElfPrefixResolver）。
// 这部分失败不会影响核心修复，只是相机相关功能可能异常。

#include "camera_hook.hpp"

#include <lsplant.hpp>
#include <dobby.h>
#include <xdl.h>

#include <string>

#include "callback_dex.h"  // 由 build.sh 生成：kCallbackDex[] / kCallbackDexSize
#include "elf_symbols.hpp"
#include "log.hpp"

namespace lrf {

namespace {

void *g_libart = nullptr;
ElfPrefixResolver *g_prefix = nullptr;

bool InitLSPlant(JNIEnv *env) {
    g_libart = xdl_open("libart.so", XDL_DEFAULT);
    if (!g_libart) {
        LOGE("xdl_open(libart.so) failed");
        return false;
    }
    g_prefix = new ElfPrefixResolver("/libart.so");

    lsplant::InitInfo info{
        .inline_hooker =
            [](void *target, void *hooker) -> void * {
                dobby_dummy_func_t orig = nullptr;
                if (DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(hooker), &orig) != 0) {
                    LOGW("inline hook %p failed", target);
                    return nullptr;
                }
                return reinterpret_cast<void *>(orig);
            },
        .inline_unhooker = [](void *target) -> bool { return DobbyDestroy(target) == 0; },
        .art_symbol_resolver =
            [](std::string_view symbol) -> void * {
                std::string name(symbol);
                void *addr = xdl_sym(g_libart, name.c_str(), nullptr);       // .dynsym
                if (!addr) addr = xdl_dsym(g_libart, name.c_str(), nullptr);  // .symtab / .gnu_debugdata
                return addr;
            },
        .art_symbol_prefix_resolver =
            [](std::string_view prefix) -> void * {
                return g_prefix ? g_prefix->FindByPrefix(prefix) : nullptr;
            },
    };
    bool ok = lsplant::Init(env, info);
    // 符号只在初始化时解析；释放前缀索引（可能有数 MB）
    delete g_prefix;
    g_prefix = nullptr;
    if (!ok) {
        LOGE("lsplant::Init failed (unsupported ART?)");
        return false;
    }
    return true;
}

// 用 InMemoryDexClassLoader 加载嵌入的回调类，返回 ReturnFalse 实例和其 callback Method
bool LoadCallback(JNIEnv *env, jobject *hooker_out, jobject *callback_out) {
    jclass cl_class = env->FindClass("java/lang/ClassLoader");
    jmethodID get_system = env->GetStaticMethodID(cl_class, "getSystemClassLoader",
                                                  "()Ljava/lang/ClassLoader;");
    jobject parent = env->CallStaticObjectMethod(cl_class, get_system);

    jobject buffer = env->NewDirectByteBuffer(const_cast<unsigned char *>(kCallbackDex),
                                              (jlong)kCallbackDexSize);
    jclass imcl = env->FindClass("dalvik/system/InMemoryDexClassLoader");
    jmethodID ctor =
        env->GetMethodID(imcl, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V");
    jobject loader = env->NewObject(imcl, ctor, buffer, parent);
    if (env->ExceptionCheck() || !loader) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        LOGE("failed to create InMemoryDexClassLoader");
        return false;
    }

    jmethodID load_class =
        env->GetMethodID(cl_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    jstring name = env->NewStringUTF("com.yomifix.zygisk.ReturnFalse");
    auto cls = (jclass)env->CallObjectMethod(loader, load_class, name);
    if (env->ExceptionCheck() || !cls) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        LOGE("failed to load callback class");
        return false;
    }
    jobject hooker = env->NewObject(cls, env->GetMethodID(cls, "<init>", "()V"));
    jmethodID cb = env->GetMethodID(cls, "callback", "([Ljava/lang/Object;)Ljava/lang/Object;");
    if (env->ExceptionCheck() || !hooker || !cb) {
        env->ExceptionClear();
        LOGE("failed to prepare callback");
        return false;
    }
    *hooker_out = env->NewGlobalRef(hooker);
    *callback_out = env->NewGlobalRef(env->ToReflectedMethod(cls, cb, JNI_FALSE));
    return true;
}

jobject FindStaticMethod(JNIEnv *env, const char *cls_name, const char *method,
                         const char *sig) {
    jclass cls = env->FindClass(cls_name);
    if (env->ExceptionCheck() || !cls) {
        env->ExceptionClear();
        return nullptr;
    }
    jmethodID mid = env->GetStaticMethodID(cls, method, sig);
    if (env->ExceptionCheck() || !mid) {
        env->ExceptionClear();
        return nullptr;
    }
    return env->ToReflectedMethod(cls, mid, JNI_TRUE);
}

jobject FindMethod(JNIEnv *env, const char *cls_name, const char *method, const char *sig) {
    jclass cls = env->FindClass(cls_name);
    if (env->ExceptionCheck() || !cls) {
        env->ExceptionClear();
        return nullptr;
    }
    jmethodID mid = env->GetMethodID(cls, method, sig);
    if (env->ExceptionCheck() || !mid) {
        env->ExceptionClear();
        return nullptr;
    }
    return env->ToReflectedMethod(cls, mid, JNI_FALSE);
}

void HookReturnFalse(JNIEnv *env, jobject hooker, jobject callback, const char *cls,
                     const char *method) {
    jobject target = FindStaticMethod(env, cls, method, "()Z");
    if (!target) {
        LOGI("skip %s.%s: not present (not a LineageOS framework?)", cls, method);
        return;
    }
    jobject backup = lsplant::Hook(env, target, hooker, callback);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    if (backup) {
        LOGI("hooked %s.%s -> false", cls, method);
    } else {
        LOGE("failed to hook %s.%s", cls, method);
    }
}

// 防止调用方在 AOT/JIT 时把被 hook 的方法内联掉
void DeoptimizeCaller(JNIEnv *env, jobject method, const char *desc) {
    if (!method) return;
    if (!lsplant::Deoptimize(env, method)) LOGW("deoptimize %s failed", desc);
    if (env->ExceptionCheck()) env->ExceptionClear();
}

}  // namespace

void InstallCameraHooks(JNIEnv *env) {
    if (env->PushLocalFrame(64) != 0) {
        env->ExceptionClear();
        return;
    }
    do {
        if (!InitLSPlant(env)) {
            LOGW("camera compatibility hooks disabled; core fix still active");
            break;
        }
        jobject hooker = nullptr, callback = nullptr;
        if (!LoadCallback(env, &hooker, &callback)) break;

        HookReturnFalse(env, hooker, callback, "android/hardware/Camera", "shouldExposeAuxCamera");
        HookReturnFalse(env, hooker, callback, "android/hardware/camera2/utils/SurfaceUtils",
                        "isPrivilegedApp");

        DeoptimizeCaller(env, FindStaticMethod(env, "android/hardware/Camera", "getNumberOfCameras", "()I"),
                         "Camera.getNumberOfCameras");
        DeoptimizeCaller(env,
                         FindMethod(env, "android/hardware/camera2/CameraManager$CameraManagerGlobal",
                                    "extractCameraIdListLocked", "()[Ljava/lang/String;"),
                         "CameraManagerGlobal.extractCameraIdListLocked");
    } while (false);
    env->PopLocalFrame(nullptr);
}

}  // namespace lrf
