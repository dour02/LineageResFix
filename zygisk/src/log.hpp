#pragma once

#include <android/log.h>

#define LRF_TAG "LineageResFix"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LRF_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LRF_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LRF_TAG, __VA_ARGS__)
