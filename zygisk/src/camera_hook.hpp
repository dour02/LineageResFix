#pragma once

#include <jni.h>

namespace lrf {

// 安装相机兼容 hook（LSPlant）。失败只记录日志，不影响核心修复。
void InstallCameraHooks(JNIEnv *env);

}  // namespace lrf
