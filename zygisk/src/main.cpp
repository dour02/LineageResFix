// LineageResFix —— Zygisk 版
//
// 只对模块目录 apps.txt 中列出的应用生效（配置由 root 伴生进程读取后告知，见 QueryConfig）：
//   1. 从进程的系统资源列表中移除 LineageOS 的 org.lineageos.platform-res.apk（package id 0x3f），
//      避免与插件化 App 自己的 0x3f 资源冲突；
//   2. 用 LSPlant 让 Lineage 的相机辅助方法返回 false，避免资源移除后打开摄像头崩溃。
//      （模块目录下存在 disable_camera_hook 文件时跳过这一步）
// 其余进程立即卸载本库，不做任何修改。

#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstring>
#include <string>
#include <string_view>

#include "asset_fix.hpp"
#include "camera_hook.hpp"
#include "log.hpp"
#include "zygisk.hpp"

using zygisk::Api;
using zygisk::AppSpecializeArgs;
using zygisk::ServerSpecializeArgs;

namespace {

std::string JStringToString(JNIEnv *env, jstring s) {
    if (!s) return {};
    const char *c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}

// 优先用数据目录（/data/user/0/<pkg>）推出包名；没有时用进程名去掉 ":xxx" 后缀
std::string GuessPackage(JNIEnv *env, AppSpecializeArgs *args) {
    std::string dir = JStringToString(env, args->app_data_dir);
    if (!dir.empty()) {
        while (!dir.empty() && dir.back() == '/') dir.pop_back();
        auto pos = dir.rfind('/');
        if (pos != std::string::npos) return dir.substr(pos + 1);
    }
    std::string name = JStringToString(env, args->nice_name);
    auto colon = name.find(':');
    return colon == std::string::npos ? name : name.substr(0, colon);
}

std::string ReadFileAt(int dirfd, const char *name) {
    std::string out;
    int fd = openat(dirfd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0 && out.size() < (1 << 20)) out.append(buf, n);
    close(fd);
    return out;
}

bool FileExistsAt(int dirfd, const char *name) {
    return faccessat(dirfd, name, F_OK, 0) == 0;
}

// apps.txt：每行一个包名，# 开头为注释
bool ListContains(const std::string &content, std::string_view pkg) {
    size_t start = 0;
    while (start <= content.size()) {
        size_t end = content.find('\n', start);
        if (end == std::string::npos) end = content.size();
        std::string_view line(content.data() + start, end - start);
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r'))
            line.remove_suffix(1);
        if (!line.empty() && line.front() != '#' && line == pkg) return true;
        start = end + 1;
    }
    return false;
}

constexpr const char *kModuleDir = "/data/adb/modules/lineageresfix";
constexpr uint8_t kFlagEnabled = 1 << 0;
constexpr uint8_t kFlagCameraHook = 1 << 1;
constexpr uint8_t kFlagValid = 1 << 7;  // 区分“伴生进程回复了 0”和“通信失败”

bool ReadFull(int fd, void *buf, size_t len) {
    auto *p = static_cast<uint8_t *>(buf);
    while (len > 0) {
        ssize_t n = read(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= n;
    }
    return true;
}

bool WriteFull(int fd, const void *buf, size_t len) {
    auto *p = static_cast<const uint8_t *>(buf);
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= n;
    }
    return true;
}

uint8_t ComputeFlags(int dirfd, std::string_view pkg) {
    uint8_t flags = kFlagValid;
    if (ListContains(ReadFileAt(dirfd, "apps.txt"), pkg)) flags |= kFlagEnabled;
    if (!FileExistsAt(dirfd, "disable_camera_hook")) flags |= kFlagCameraHook;
    return flags;
}

// 伴生进程（root，运行在 Zygisk 守护进程侧）：读取 apps.txt 后只回复一个字节。
// 不能把模块目录的 fd 传给 App 进程：部分 SELinux 策略（如 KernelSU + ZygiskNext）
// 不允许 zygote 域读取 adb_data_file，内核会在传递时丢弃该 fd。
void CompanionHandler(int client) {
    uint32_t len = 0;
    std::string pkg;
    uint8_t flags = 0;
    if (ReadFull(client, &len, sizeof(len)) && len > 0 && len < 512) {
        pkg.resize(len);
        if (ReadFull(client, pkg.data(), len)) {
            int dirfd = open(kModuleDir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dirfd >= 0) {
                flags = ComputeFlags(dirfd, pkg);
                close(dirfd);
            }
        }
    }
    WriteFull(client, &flags, 1);
}

}  // namespace

REGISTER_ZYGISK_COMPANION(CompanionHandler)

class LineageResFix : public zygisk::ModuleBase {
public:
    void onLoad(Api *api, JNIEnv *env) override {
        api_ = api;
        env_ = env;
    }

    void preAppSpecialize(AppSpecializeArgs *args) override {
        enabled_ = false;
        if (args->is_child_zygote && *args->is_child_zygote) {
            api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }
        package_ = GuessPackage(env_, args);

        if (!package_.empty()) {
            uint8_t flags = QueryConfig();
            enabled_ = flags & kFlagEnabled;
            camera_hook_ = flags & kFlagCameraHook;
        }
        if (!enabled_) api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

    void postAppSpecialize(const AppSpecializeArgs *) override {
        if (!enabled_) return;
        LOGI("enabled for %s", package_.c_str());

        auto result = lrf::RemoveLineageSystemAssets(env_);
        if (result != lrf::FixResult::kRemoved) {
            if (result == lrf::FixResult::kFailed) LOGE("core fix failed for %s", package_.c_str());
            api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
            return;
        }
        if (camera_hook_) {
            // 安装了 hook 后本库必须常驻，不能 dlclose
            lrf::InstallCameraHooks(env_);
        } else {
            LOGI("camera hooks disabled by disable_camera_hook");
            api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
        }
    }

    void preServerSpecialize(ServerSpecializeArgs *) override {
        api_->setOption(zygisk::DLCLOSE_MODULE_LIBRARY);
    }

private:
    // 优先问伴生进程；不可用时退回直接读模块目录（Magisk 下通常可行）
    uint8_t QueryConfig() {
        int fd = api_->connectCompanion();
        if (fd >= 0) {
            timeval tv{.tv_sec = 2, .tv_usec = 0};  // 避免伴生进程异常时卡住应用启动
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            uint32_t len = package_.size();
            uint8_t flags = 0;
            bool ok = WriteFull(fd, &len, sizeof(len)) && WriteFull(fd, package_.data(), len) &&
                      ReadFull(fd, &flags, 1);
            close(fd);
            if (ok && (flags & kFlagValid)) return flags;
            LOGW("companion query failed for %s (ok=%d flags=0x%x)", package_.c_str(), ok, flags);
        }
        int dirfd = api_->getModuleDir();
        if (dirfd >= 0) {
            uint8_t flags = ComputeFlags(dirfd, package_);
            // 读不到 apps.txt 时 ComputeFlags 只会得到“未启用”，无法区分；这里不再细分
            return flags;
        }
        return 0;
    }

    Api *api_ = nullptr;
    JNIEnv *env_ = nullptr;
    std::string package_;
    bool enabled_ = false;
    bool camera_hook_ = true;
};

REGISTER_ZYGISK_MODULE(LineageResFix)
