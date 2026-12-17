#pragma once

#include <filesystem>

namespace textlt {

inline std::filesystem::path FullClipboardPath(const std::filesystem::path& path) {
    if (path.empty()) return {};
    std::error_code error;
    auto full = std::filesystem::absolute(path, error);
    return error ? std::filesystem::path{} : full.lexically_normal();
}

inline std::filesystem::path RelativeClipboardPath(
    const std::filesystem::path& path, const std::filesystem::path& root) {
    const auto full = FullClipboardPath(path);
    const auto base = FullClipboardPath(root);
    if (full.empty() || base.empty()) return {};
    return full.lexically_relative(base);
}

} // namespace textlt
