#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lrf {

// 在已加载的 ELF（如 libart.so）中按名称前缀查找符号。
// 会依次搜索 .dynsym、.symtab 以及 .gnu_debugdata（xz 压缩的 mini debug info）中的 .symtab。
// 仅供 LSPlant 的 art_symbol_prefix_resolver 使用（少数 ART 内部函数带 LTO 后缀）。
class ElfPrefixResolver {
public:
    explicit ElfPrefixResolver(std::string_view lib_suffix);

    bool valid() const { return bias_ != 0; }

    void *FindByPrefix(std::string_view prefix);

private:
    struct Sym {
        std::string name;
        uintptr_t value;
    };

    void Load();
    void ParseElf(const uint8_t *data, size_t size, bool allow_debugdata);

    std::string path_;
    uintptr_t bias_ = 0;
    bool loaded_ = false;
    std::vector<Sym> syms_;
};

}  // namespace lrf
