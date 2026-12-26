#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pluteus::media {

struct StoredFile {
    std::string sha256;
    std::string extension;
    std::uint64_t bytes;
};

// <sha[0:2]>/<sha>.<extension>, relative to the media root.
std::filesystem::path relative_path(std::string_view sha256, std::string_view extension);

// Flushes the copy before publication; uses directory sync on POSIX and a
// write-through move on Windows.
// An intact existing copy is kept; a missing or damaged one is replaced.
StoredFile store(const std::filesystem::path& media_root, const std::filesystem::path& source);

bool probe_readable(const std::filesystem::path& path);

// Empty when the file cannot be read.
std::optional<std::string> hash_file(const std::filesystem::path& path);

} // namespace pluteus::media
