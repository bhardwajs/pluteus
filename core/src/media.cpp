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
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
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

[[noreturn]] void io_error(const std::string& what, const fs::path& path) {
    throw Error(ErrorCode::Io, what + ": " + path_to_utf8(path));
}

#ifdef _WIN32
using Native = HANDLE;
constexpr auto kDefaultDirectory = nullptr;
struct NativeCloser {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, NativeCloser>;

File as_stream(Handle handle, bool write) {
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle.get()),
                                  _O_BINARY | (write ? _O_WRONLY : _O_RDONLY));
    if (fd < 0) {
        return {};
    }
    handle.release();
    if (auto* stream = _fdopen(fd, write ? "wb" : "rb")) {
        return File(stream);
    }
    _close(fd);
    return {};
}
#else
using Native = int;
constexpr auto kDefaultDirectory = AT_FDCWD;

File as_stream(int fd, bool write) {
    if (auto* stream = ::fdopen(fd, write ? "wb" : "rb")) {
        return File(stream);
    }
    ::close(fd);
    return {};
}
#endif

bool path_not_found() {
#ifdef _WIN32
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
#else
    return errno == ENOENT;
#endif
}

File open_regular_file(const fs::path& path, bool follow_symlinks,
                       [[maybe_unused]] Native parent = kDefaultDirectory,
                       [[maybe_unused]] bool reuse = false, bool* missing = nullptr) {
#ifdef _WIN32
    if (follow_symlinks) {
        std::error_code error;
        if (!fs::is_regular_file(fs::status(path, error))) {
            return {};
        }
    }
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ | (reuse ? GENERIC_WRITE : 0),
                                    // Concurrent imports of the same image each open the copy
                                    // with write access to flush it.
                                    reuse ? FILE_SHARE_READ | FILE_SHARE_WRITE :
                                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    follow_symlinks ? 0 : FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        if (missing) {
            *missing = path_not_found();
        }
        return {};
    }
    Handle file(handle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (!follow_symlinks && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) {
        return {};
    }
    return as_stream(std::move(file), false);
#else
    struct stat status {};
    if (::fstatat(parent, path.c_str(), &status, follow_symlinks ? 0 : AT_SYMLINK_NOFOLLOW) != 0) {
        if (missing) {
            *missing = path_not_found();
        }
        return {};
    }
    if (!S_ISREG(status.st_mode)) {
        return {};
    }
    // A replacement between the status check and open must not block on a FIFO.
    const int fd = ::openat(parent, path.c_str(), O_RDONLY |
                            O_CLOEXEC | O_NONBLOCK | (follow_symlinks ? 0 : O_NOFOLLOW));
    if (fd < 0) {
        if (missing) {
            *missing = path_not_found();
        }
        return {};
    }
    struct stat opened {};
    if (::fstat(fd, &opened) == 0 && S_ISREG(opened.st_mode)) {
        return as_stream(fd, false);
    }
    ::close(fd);
    return {};
#endif
}

bool sync_contents(std::FILE* file) {
#ifdef _WIN32
    return FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)))) != 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

class Directory {
public:
    explicit Directory(fs::path path, const Directory* parent = nullptr, bool create = false)
        : path_(std::move(path)) {
        const auto name = parent ? parent->child(path_.filename()) : path_;
#ifdef _WIN32
        if (create && !CreateDirectoryW(name.c_str(), nullptr) &&
            GetLastError() != ERROR_ALREADY_EXISTS) {
            io_error("cannot create media directory", path_);
        }
        // Deny delete sharing to pin the verified directory against renames.
        // Win32 publication needs write sharing on the containing directories.
        const auto handle = CreateFileW(name.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
                                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            handle_.reset(handle);
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(handle, &info) ||
                !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                handle_.reset();
            }
        } else {
            missing_ = path_not_found();
        }
#else
        const auto dir = parent ? parent->native() : kDefaultDirectory;
        if (create && ::mkdirat(dir, name.c_str(), 0700) != 0 && errno != EEXIST) {
            io_error("cannot create media directory", path_);
        }
        fd_ = ::openat(dir, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        missing_ = fd_ < 0 && path_not_found();
#endif
    }

    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;
    ~Directory() {
#ifndef _WIN32
        if (fd_ >= 0) {
            ::close(fd_);
        }
#endif
    }

    explicit operator bool() const {
#ifdef _WIN32
        return static_cast<bool>(handle_);
#else
        return fd_ >= 0;
#endif
    }

    bool missing() const noexcept { return missing_; }

    Native native() const {
#ifdef _WIN32
        return handle_.get();
#else
        return fd_;
#endif
    }

    fs::path child(const fs::path& name) const {
#ifdef _WIN32
        return path_ / name;
#else
        return name;
#endif
    }

    void require() const {
        if (!*this) {
            io_error("cannot open a real media directory", path_);
        }
    }

    void sync() const {
#ifndef _WIN32
        require();
        if (::fsync(fd_) != 0) {
            io_error("cannot sync directory", path_);
        }
#endif
    }

private:
    fs::path path_;
    bool missing_ = false;
#ifdef _WIN32
    Handle handle_;
#else
    int fd_ = -1;
#endif
};

void create_parents(const fs::path& path) {
#ifdef _WIN32
    fs::create_directories(path);
#else
    if (fs::is_directory(path)) {
        return;
    }
    const auto parent = path.parent_path();
    create_parents(parent);
    fs::create_directory(path);
    Directory(fs::canonical(parent)).sync();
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

fs::path temp_name() {
    static constexpr char kHex[] = "0123456789abcdef";
    std::random_device random;
    std::string name = ".import-";
    for (int i = 0; i < 4; ++i) {
        const auto bits = random();
        for (int shift = 28; shift >= 0; shift -= 4) {
            name.push_back(kHex[(bits >> shift) & 0xf]);
        }
    }
    return name + ".tmp";
}

class TempFile {
public:
    explicit TempFile(const Directory& parent) : parent_(parent), path_(parent.child(temp_name())) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        if (created_) {
#ifdef _WIN32
            DeleteFileW(path_.c_str());
#else
            ::unlinkat(parent_.native(), path_.c_str(), 0);
#endif
        }
    }

    File create() {
#ifdef _WIN32
        const auto handle = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr,
                                        CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            created_ = true;
            return as_stream(Handle(handle), true);
        }
#else
        // Owner-only, so importing a private source never broadens access.
        const int fd = ::openat(parent_.native(), path_.c_str(),
                                O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            created_ = true;
            return as_stream(fd, true);
        }
#endif
        return {};
    }

    void publish(const Directory& shard, const fs::path& destination) {
#ifdef _WIN32
        if (!MoveFileExW(path_.c_str(), shard.child(destination.filename()).c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
            io_error("cannot publish image (" + error.message() + ")", destination);
        }
#else
        if (::renameat(parent_.native(), path_.c_str(), shard.native(),
                       destination.filename().c_str()) != 0) {
            const std::error_code error(errno, std::generic_category());
            io_error("cannot publish image (" + error.message() + ")", destination);
        }
#endif
        created_ = false;
    }

private:
    const Directory& parent_;
    fs::path path_;
    bool created_ = false;
};

std::optional<std::string> hash_stream(std::FILE* file) {
    Sha256 hash;
    std::vector<std::uint8_t> buffer(64 * 1024);
    while (const std::size_t read = std::fread(buffer.data(), 1, buffer.size(), file)) {
        hash.update(buffer.data(), read);
    }
    if (std::ferror(file)) {
        return std::nullopt;
    }
    return hash.hex_digest();
}

struct ManagedFile {
    File stream;
    bool missing;
};

ManagedFile open_managed_file(const fs::path& path) {
    const auto shard_path = path.parent_path();
    const Directory root(shard_path.parent_path());
    if (!root) {
        return {{}, root.missing()};
    }
    const Directory shard(shard_path, &root);
    if (!shard) {
        return {{}, shard.missing()};
    }
    bool missing = false;
    auto file = open_regular_file(shard.child(path.filename()), /*follow_symlinks=*/false,
                                  shard.native(), /*reuse=*/false, &missing);
    return {std::move(file), missing};
}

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

    auto root = fs::absolute(media_root);
    while (root != root.root_path() && (!root.has_filename() || root.filename() == ".")) {
        root = root.parent_path();
    }
    if (root == root.root_path() || root.filename() == "..") {
        io_error("media root must name a directory", media_root);
    }
    create_parents(root.parent_path());
    const auto canonical_parent = fs::canonical(root.parent_path());
    const Directory parent(canonical_parent);
    parent.require();
    root = canonical_parent / root.filename();
    const Directory media(root, &parent, true);
    media.require();

    TempFile temp(media);
    File out = temp.create();
    if (!out) {
        io_error("cannot create temporary image", root);
    }

    std::uint64_t total = head_size;
    hash.update(head.data(), head_size);
    if (head_size > 0 && std::fwrite(head.data(), 1, head_size, out.get()) != head_size) {
        io_error("cannot write temporary image", root);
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
            io_error("cannot write temporary image", root);
        }
        total += read;
    }
    in.reset();

    if (std::fflush(out.get()) != 0 || !sync_contents(out.get())) {
        io_error("cannot flush temporary image", root);
    }
    out.reset();

    StoredFile stored{hash.hex_digest(), std::string(*extension), total};
    const auto destination = root / relative_path(stored.sha256, stored.extension);
    const Directory shard(destination.parent_path(), &media, true);
    shard.require();
    auto existing = open_regular_file(shard.child(destination.filename()), false, shard.native(),
                                      /*reuse=*/true);
    bool verified = existing && hash_stream(existing.get()) == stored.sha256 &&
                    sync_contents(existing.get());
#ifndef _WIN32
    if (verified) {
        struct stat opened {}, named {};
        verified = ::fstat(::fileno(existing.get()), &opened) == 0 &&
                   ::fstatat(shard.native(), destination.filename().c_str(), &named,
                             AT_SYMLINK_NOFOLLOW) == 0 &&
                   opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
    }
#endif
    if (!verified) {
        existing.reset();
        temp.publish(shard, destination);
    }
    shard.sync();
    media.sync();
    parent.sync();
    return stored;
}

ImageFileState probe_file_state(const fs::path& path) {
    auto [in, missing] = open_managed_file(path);
    if (!in) {
        return missing ? ImageFileState::Missing : ImageFileState::Unavailable;
    }
    std::fgetc(in.get());
    return std::ferror(in.get()) ? ImageFileState::Unavailable : ImageFileState::Present;
}

bool probe_readable(const fs::path& path) {
    return probe_file_state(path) == ImageFileState::Present;
}

std::optional<std::string> hash_file(const fs::path& path) {
    File in = open_managed_file(path).stream;
    if (!in) {
        return std::nullopt;
    }
    return hash_stream(in.get());
}

} // namespace pluteus::media
