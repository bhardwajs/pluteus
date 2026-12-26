#include "media.hpp"

#include "pluteus/error.hpp"
#include "pluteus/paths.hpp"
#include "sha256.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pluteus::media {
namespace {

namespace fs = std::filesystem;

struct FileCloser {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, FileCloser>;

File open_file(const fs::path& path, const char* mode) {
#ifdef _WIN32
    std::wstring wide_mode(mode, mode + std::strlen(mode));
    return File(_wfopen(path.c_str(), wide_mode.c_str()));
#else
    return File(std::fopen(path.c_str(), mode));
#endif
}

File open_regular_file(const fs::path& path, bool follow_symlinks) {
    std::error_code error;
    const auto status = follow_symlinks ? fs::status(path, error) : fs::symlink_status(path, error);
    if (error || !fs::is_regular_file(status)) {
        return {};
    }
#ifdef _WIN32
    return open_file(path, "rb");
#else
    // A replacement between the status check and open must not block on a FIFO.
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK |
                                           (follow_symlinks ? 0 : O_NOFOLLOW));
    if (fd < 0) {
        return {};
    }
    struct stat opened {};
    if (::fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode)) {
        if (auto* stream = ::fdopen(fd, "rb")) {
            return File(stream);
        }
    }
    ::close(fd);
    return {};
#endif
}

[[noreturn]] void io_error(const std::string& what, const fs::path& path) {
    throw Error(ErrorCode::Io, what + ": " + path_to_utf8(path));
}

bool sync(std::FILE* file) {
    if (std::fflush(file) != 0) {
        return false;
    }
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

#ifndef _WIN32
void sync_directory(const fs::path& dir) {
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        io_error("cannot open directory for syncing", dir);
    }
    const int sync_result = fsync(fd);
    const int sync_error = errno;
    const int close_result = ::close(fd);
    if (sync_result != 0) {
        errno = sync_error;
        io_error("cannot sync directory", dir);
    }
    if (close_result != 0) {
        io_error("cannot close directory", dir);
    }
}
#endif

void sync_media_directories([[maybe_unused]] const fs::path& media_root,
                            [[maybe_unused]] const fs::path& shard) {
#ifndef _WIN32
    sync_directory(shard);
    sync_directory(media_root);
    sync_directory(media_root.parent_path());
#endif
}

void publish(const fs::path& source, const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
        io_error("cannot publish image (" + error.message() + ")", destination);
    }
#else
    std::error_code error;
    fs::rename(source, destination, error);
    if (error) {
        io_error("cannot publish image (" + error.message() + ")", destination);
    }
#endif
}

std::optional<std::string_view> sniff_extension(const std::uint8_t* head, std::size_t size) {
    const auto starts = [&](std::size_t offset, std::string_view magic) {
        return size >= offset + magic.size() &&
               std::memcmp(head + offset, magic.data(), magic.size()) == 0;
    };
    if (starts(0, "\xFF\xD8\xFF")) {
        return "jpg";
    }
    if (starts(0, "\x89PNG\r\n\x1A\n")) {
        return "png";
    }
    if (starts(0, "GIF87a") || starts(0, "GIF89a")) {
        return "gif";
    }
    if (starts(0, "RIFF") && starts(8, "WEBP")) {
        return "webp";
    }
    if (starts(0, "BM")) {
        return "bmp";
    }
    return std::nullopt;
}

fs::path temp_path(const fs::path& media_root) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::random_device random;
    std::string name = ".import-";
    for (int i = 0; i < 4; ++i) {
        const auto bits = random();
        for (int shift = 28; shift >= 0; shift -= 4) {
            name.push_back(kHex[(bits >> shift) & 0xf]);
        }
    }
    return media_root / (name + ".tmp");
}

class TempFile {
public:
    explicit TempFile(fs::path path) : path_(std::move(path)) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove(path_, ignored);
        }
    }

    void release() noexcept { path_.clear(); }

private:
    fs::path path_;
};

} // namespace

fs::path relative_path(std::string_view sha256, std::string_view extension) {
    const bool valid_hash =
        sha256.size() == 64 &&
        std::all_of(sha256.begin(), sha256.end(), [](char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
    const bool valid_extension = extension == "jpg" || extension == "png" ||
                                 extension == "gif" || extension == "webp" ||
                                 extension == "bmp";
    if (!valid_hash || !valid_extension) {
        throw Error(ErrorCode::Corrupt, "invalid image path metadata in catalog");
    }
    return fs::path(std::string(sha256.substr(0, 2))) /
           (std::string(sha256) + "." + std::string(extension));
}

StoredFile store(const fs::path& media_root, const fs::path& source) {
    File in = open_regular_file(source, /*follow_symlinks=*/true);
    if (!in) {
        io_error("cannot open image as a regular file", source);
    }

    Sha256 hash;
    std::vector<std::uint8_t> buffer(64 * 1024);
    std::array<std::uint8_t, 16> head{};
    const std::size_t head_size = std::fread(head.data(), 1, head.size(), in.get());
    if (std::ferror(in.get())) {
        io_error("cannot read image", source);
    }
    const auto extension = sniff_extension(head.data(), head_size);
    if (!extension) {
        throw Error(ErrorCode::UnsupportedFormat,
                    "not a JPEG, PNG, GIF, WebP or BMP image: " + path_to_utf8(source));
    }

    fs::create_directories(media_root);
#ifndef _WIN32
    sync_directory(media_root.parent_path());
    sync_directory(media_root);
#endif
    const auto path = temp_path(media_root);
    TempFile temp(path);
    File out = open_file(path, "wbx");
    if (!out) {
        temp.release();
        io_error("cannot create file", path);
    }

    std::uint64_t total = head_size;
    hash.update(head.data(), head_size);
    if (head_size > 0 && std::fwrite(head.data(), 1, head_size, out.get()) != head_size) {
        io_error("cannot write file", path);
    }
    while (true) {
        const std::size_t read = std::fread(buffer.data(), 1, buffer.size(), in.get());
        if (read == 0) {
            if (std::ferror(in.get())) {
                io_error("cannot read image", source);
            }
            break;
        }
        hash.update(buffer.data(), read);
        if (std::fwrite(buffer.data(), 1, read, out.get()) != read) {
            io_error("cannot write file", path);
        }
        total += read;
    }
    in.reset();

    if (!sync(out.get())) {
        io_error("cannot write file", path);
    }
    out.reset();

    StoredFile stored{hash.hex_digest(), std::string(*extension), total};
    const fs::path destination = media_root / relative_path(stored.sha256, stored.extension);
    fs::create_directories(destination.parent_path());
    if (hash_file(destination) != stored.sha256) {
        publish(path, destination);
        temp.release();
    }
    sync_media_directories(media_root, destination.parent_path());
    return stored;
}

bool probe_readable(const fs::path& path) {
    File in = open_regular_file(path, /*follow_symlinks=*/false);
    if (!in) {
        return false;
    }
    std::fgetc(in.get());
    return !std::ferror(in.get());
}

std::optional<std::string> hash_file(const fs::path& path) {
    File in = open_regular_file(path, /*follow_symlinks=*/false);
    if (!in) {
        return std::nullopt;
    }
    Sha256 hash;
    std::vector<std::uint8_t> buffer(64 * 1024);
    while (const std::size_t read = std::fread(buffer.data(), 1, buffer.size(), in.get())) {
        hash.update(buffer.data(), read);
    }
    if (std::ferror(in.get())) {
        return std::nullopt;
    }
    return hash.hex_digest();
}

} // namespace pluteus::media
