#pragma once

#include "pluteus/model.hpp"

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

// Copies `source` into the media root under its SHA-256 name. The copy is
// flushed and atomically renamed into place; directory sync is used on POSIX and
// a write-through move on Windows. An intact existing copy is kept only if it
// can be flushed.
//
// The media root is expected to be a per-user application directory on a local
// filesystem (NTFS, ext4, APFS, or similar) that only Pluteus writes to. The media
// root and shard must be real directories, not symlinks or reparse points.
// Hostile concurrent writers, and filesystems without atomic rename or POSIX/NTFS
// permissions, are out of scope.
StoredFile store(const std::filesystem::path& media_root, const std::filesystem::path& source);

// These helpers expect a path of the form <media root>/<shard>/<filename>.
ImageFileState probe_file_state(const std::filesystem::path& path);
bool probe_readable(const std::filesystem::path& path);

// Empty when the file cannot be read.
std::optional<std::string> hash_file(const std::filesystem::path& path);

} // namespace pluteus::media
