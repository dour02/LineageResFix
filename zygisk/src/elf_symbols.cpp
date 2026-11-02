#include "elf_symbols.hpp"

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include "log.hpp"

extern "C" int xdl_lzma_decompress(uint8_t *src, size_t src_size, uint8_t **dst, size_t *dst_size);

namespace lrf {

namespace {

struct FindCtx {
    std::string_view suffix;
    std::string path;
    uintptr_t bias = 0;
};

bool EndsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

}  // namespace

ElfPrefixResolver::ElfPrefixResolver(std::string_view lib_suffix) {
    FindCtx ctx{lib_suffix, {}, 0};
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) -> int {
            auto *c = static_cast<FindCtx *>(data);
            if (info->dlpi_name && EndsWith(info->dlpi_name, c->suffix)) {
                c->path = info->dlpi_name;
                c->bias = info->dlpi_addr;
                return 1;
            }
            return 0;
        },
        &ctx);
    path_ = ctx.path;
    bias_ = ctx.bias;
    if (!valid()) LOGW("prefix resolver: %.*s not found in loaded libraries",
                       (int)lib_suffix.size(), lib_suffix.data());
}

void ElfPrefixResolver::ParseElf(const uint8_t *data, size_t size, bool allow_debugdata) {
    if (size < sizeof(ElfW(Ehdr))) return;
    auto *eh = reinterpret_cast<const ElfW(Ehdr) *>(data);
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_shoff == 0 ||
        eh->e_shentsize != sizeof(ElfW(Shdr)) ||
        eh->e_shoff + (size_t)eh->e_shnum * sizeof(ElfW(Shdr)) > size) {
        return;
    }
    auto *sh = reinterpret_cast<const ElfW(Shdr) *>(data + eh->e_shoff);
    const char *shstr = nullptr;
    if (eh->e_shstrndx < eh->e_shnum && sh[eh->e_shstrndx].sh_offset < size) {
        shstr = reinterpret_cast<const char *>(data + sh[eh->e_shstrndx].sh_offset);
    }

    for (int i = 0; i < eh->e_shnum; i++) {
        const auto &s = sh[i];
        if (s.sh_type == SHT_NOBITS || s.sh_offset + s.sh_size > size) continue;

        if ((s.sh_type == SHT_SYMTAB || s.sh_type == SHT_DYNSYM) && s.sh_link < eh->e_shnum &&
            s.sh_entsize == sizeof(ElfW(Sym))) {
            const auto &strsec = sh[s.sh_link];
            if (strsec.sh_offset + strsec.sh_size > size) continue;
            auto *strtab = reinterpret_cast<const char *>(data + strsec.sh_offset);
            auto *syms = reinterpret_cast<const ElfW(Sym) *>(data + s.sh_offset);
            size_t n = s.sh_size / sizeof(ElfW(Sym));
            for (size_t k = 0; k < n; k++) {
                const auto &sym = syms[k];
                if (sym.st_value == 0 || sym.st_shndx == SHN_UNDEF ||
                    sym.st_name >= strsec.sh_size) {
                    continue;
                }
                const char *name = strtab + sym.st_name;
                if (strncmp(name, "_ZN3art", 7) != 0) continue;  // 只保留 ART 符号，节省内存
                syms_.push_back({name, (uintptr_t)sym.st_value});
            }
        } else if (allow_debugdata && shstr && s.sh_name < sh[eh->e_shstrndx].sh_size &&
                   strcmp(shstr + s.sh_name, ".gnu_debugdata") == 0) {
            uint8_t *out = nullptr;
            size_t out_size = 0;
            if (xdl_lzma_decompress(const_cast<uint8_t *>(data + s.sh_offset), s.sh_size, &out,
                                    &out_size) == 0 &&
                out) {
                ParseElf(out, out_size, false);
                free(out);
            } else {
                LOGW("prefix resolver: failed to decompress .gnu_debugdata");
            }
        }
    }
}

void ElfPrefixResolver::Load() {
    loaded_ = true;
    if (!valid() || path_.empty()) return;
    int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        LOGW("prefix resolver: cannot open %s", path_.c_str());
        return;
    }
    struct stat st{};
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        void *map = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            ParseElf(static_cast<const uint8_t *>(map), st.st_size, true);
            munmap(map, st.st_size);
        }
    }
    close(fd);
    LOGI("prefix resolver: %zu ART symbols indexed from %s", syms_.size(), path_.c_str());
}

void *ElfPrefixResolver::FindByPrefix(std::string_view prefix) {
    if (!loaded_) Load();
    for (const auto &s : syms_) {
        if (std::string_view(s.name).substr(0, prefix.size()) == prefix) {
            return reinterpret_cast<void *>(bias_ + s.value);
        }
    }
    return nullptr;
}

}  // namespace lrf
