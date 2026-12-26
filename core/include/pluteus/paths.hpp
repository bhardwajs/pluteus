#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace pluteus {

// Library paths cross the C ABI as UTF-8 on every platform.
inline std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

inline std::string path_to_utf8(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

} // namespace pluteus
