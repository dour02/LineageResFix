#pragma once

#include <jni.h>

namespace lrf {

enum class FixResult { kRemoved, kNotPresent, kFailed };

// 从当前进程的系统资源列表中移除 org.lineageos.platform-res.apk。
FixResult RemoveLineageSystemAssets(JNIEnv *env);

}  // namespace lrf
