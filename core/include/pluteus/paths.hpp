#pragma once

#include <filesystem>
#include <string>

namespace pluteus {

inline std::string path_to_utf8(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

} // namespace pluteus
