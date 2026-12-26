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
// The media root and shard must be real directories, not symlinks or reparse
// points. An intact existing copy is kept only if it can be flushed.
StoredFile store(const std::filesystem::path& media_root, const std::filesystem::path& source);

// Both helpers expect a path of the form <media root>/<shard>/<filename>.
bool probe_readable(const std::filesystem::path& path);

// Empty when the file cannot be read.
std::optional<std::string> hash_file(const std::filesystem::path& path);

} // namespace pluteus::media
