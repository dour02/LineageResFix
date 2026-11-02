// 通过 JNI 把 LineageOS 的 org.lineageos.platform-res.apk 从当前进程的系统资源列表中移除。
// 与 LSPosed 版 MainModule.fixSystemAssets() 逻辑相同。
//
// 在 Zygisk 的 postAppSpecialize 中调用：此时 App 尚未 bindApplication，
// 还没有创建任何属于 App 的 AssetManager；且 JNI 调用方是框架的 Zygote 代码，不受隐藏 API 限制。

#include "asset_fix.hpp"

#include <cstring>

#include "log.hpp"

namespace lrf {

namespace {

constexpr const char *kLineageRes = "org.lineageos.platform-res.apk";

bool CheckException(JNIEnv *env, const char *what) {
    if (env->ExceptionCheck()) {
        LOGE("JNI exception at %s", what);
        env->ExceptionDescribe();
        env->ExceptionClear();
        return true;
    }
    return false;
}

// 找静态字段；隐藏/改名时返回 nullptr（并清除 NoSuchFieldError）
jfieldID FindStaticField(JNIEnv *env, jclass cls, const char *name, const char *sig) {
    jfieldID id = env->GetStaticFieldID(cls, name, sig);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return id;
}

bool IsLineage(JNIEnv *env, jobject apk_assets, jmethodID get_asset_path) {
    if (!apk_assets) return false;
    auto path = (jstring)env->CallObjectMethod(apk_assets, get_asset_path);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    if (!path) return false;
    const char *s = env->GetStringUTFChars(path, nullptr);
    bool match = s && strstr(s, kLineageRes) != nullptr;
    if (s) env->ReleaseStringUTFChars(path, s);
    env->DeleteLocalRef(path);
    return match;
}

}  // namespace

FixResult RemoveLineageSystemAssets(JNIEnv *env) {
    if (env->PushLocalFrame(64) != 0) {
        env->ExceptionClear();
        return FixResult::kFailed;
    }
    FixResult result = FixResult::kFailed;
    jobject lock = nullptr;

    do {
        jclass am = env->FindClass("android/content/res/AssetManager");
        jclass apk = env->FindClass("android/content/res/ApkAssets");
        if (CheckException(env, "FindClass") || !am || !apk) break;

        jfieldID f_sync = FindStaticField(env, am, "sSync", "Ljava/lang/Object;");
        jfieldID f_arr = FindStaticField(env, am, "sSystemApkAssets", "[Landroid/content/res/ApkAssets;");
        jfieldID f_set = FindStaticField(env, am, "sSystemApkAssetsSet", "Landroid/util/ArraySet;");
        jfieldID f_sys = FindStaticField(env, am, "sSystem", "Landroid/content/res/AssetManager;");
        jmethodID m_get_system =
            env->GetStaticMethodID(am, "getSystem", "()Landroid/content/res/AssetManager;");
        jmethodID m_set_apk_assets =
            env->GetMethodID(am, "setApkAssets", "([Landroid/content/res/ApkAssets;Z)V");
        jmethodID m_get_path = env->GetMethodID(apk, "getAssetPath", "()Ljava/lang/String;");
        if (CheckException(env, "GetMethodID") || !f_sync || !f_arr || !f_sys || !m_get_system ||
            !m_set_apk_assets || !m_get_path) {
            LOGE("AssetManager internals not found (sSync=%p sSystemApkAssets=%p sSystem=%p)",
                 f_sync, f_arr, f_sys);
            break;
        }

        // 确保系统资源已初始化（正常情况下 zygote 中早已完成）
        env->CallStaticObjectMethod(am, m_get_system);
        if (CheckException(env, "AssetManager.getSystem")) break;

        lock = env->GetStaticObjectField(am, f_sync);
        if (!lock || env->MonitorEnter(lock) != JNI_OK) {
            lock = nullptr;
            LOGE("cannot lock AssetManager.sSync");
            break;
        }

        auto arr = (jobjectArray)env->GetStaticObjectField(am, f_arr);
        if (!arr) {
            LOGW("sSystemApkAssets is null");
            break;
        }
        jsize n = env->GetArrayLength(arr);
        jsize keep = 0;
        bool *is_lineage = new bool[n > 0 ? n : 1];
        for (jsize i = 0; i < n; i++) {
            jobject a = env->GetObjectArrayElement(arr, i);
            is_lineage[i] = IsLineage(env, a, m_get_path);
            if (!is_lineage[i]) keep++;
            env->DeleteLocalRef(a);
        }
        if (keep == n) {
            delete[] is_lineage;
            LOGI("lineage res not found in system assets (%d entries), nothing to do", n);
            result = FixResult::kNotPresent;
            break;
        }

        jobjectArray filtered = env->NewObjectArray(keep, apk, nullptr);
        if (CheckException(env, "NewObjectArray") || !filtered) {
            delete[] is_lineage;
            break;
        }
        jclass collection = env->FindClass("java/util/Collection");
        jmethodID m_remove = env->GetMethodID(collection, "remove", "(Ljava/lang/Object;)Z");
        jobject set = f_set ? env->GetStaticObjectField(am, f_set) : nullptr;

        for (jsize i = 0, j = 0; i < n; i++) {
            jobject a = env->GetObjectArrayElement(arr, i);
            if (is_lineage[i]) {
                if (set && m_remove) {
                    env->CallBooleanMethod(set, m_remove, a);
                    CheckException(env, "sSystemApkAssetsSet.remove");
                }
            } else {
                env->SetObjectArrayElement(filtered, j++, a);
            }
            env->DeleteLocalRef(a);
        }
        delete[] is_lineage;

        env->SetStaticObjectField(am, f_arr, filtered);

        // setApkAssets 会以（已过滤的）sSystemApkAssets 为基础重建系统 AssetManager
        jobject sys = env->GetStaticObjectField(am, f_sys);
        if (sys) {
            jobjectArray empty = env->NewObjectArray(0, apk, nullptr);
            env->CallVoidMethod(sys, m_set_apk_assets, empty, JNI_TRUE);
            if (CheckException(env, "sSystem.setApkAssets")) break;
        }
        LOGI("removed lineage res from system assets: %d -> %d", n, keep);
        result = FixResult::kRemoved;
    } while (false);

    if (lock) {
        env->MonitorExit(lock);
        CheckException(env, "MonitorExit");
    }
    env->PopLocalFrame(nullptr);
    return result;
}

}  // namespace lrf
