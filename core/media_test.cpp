#include "media.hpp"
#include "pluteus/error.hpp"
#include "sha256.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kImageDigest =
    "6065446ce0140a2bfd5dc9a5555f0f9610712eca5de06d054445d2df19040cce";

struct TempDirectory {
    TempDirectory() {
        std::random_device random;
        const auto candidate = fs::temp_directory_path() /
                               ("pluteus-media-test-" + std::to_string(random()) + "-" +
                                std::to_string(random()));
        if (!fs::create_directory(candidate)) {
            throw std::runtime_error("could not claim the media test directory");
        }
        path = candidate;
    }

    ~TempDirectory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }

    fs::path path;
};

void write_file(const fs::path& path, std::string_view bytes) {
    std::ofstream file(path, std::ios::binary);
    file.write(bytes.data(), std::ssize(bytes));
    file.close();
    if (!file) {
        throw std::runtime_error("could not write image fixture");
    }
}

void expect_copy(const fs::path& path, std::string_view expected) {
    std::ifstream file(path, std::ios::binary);
    if (!file || std::string(std::istreambuf_iterator<char>(file), {}) != expected) {
        throw std::runtime_error("managed copy did not match the source bytes");
    }
}

std::string image_bytes() {
    std::string bytes = "\x89PNG\r\n\x1A\n";
    bytes.append(128 * 1024, 'x');
    bytes += "tail";
    return bytes;
}

void test_sha256() {
    const auto expect = [](std::string_view input, std::string_view digest) {
        pluteus::Sha256 hash;
        hash.update(input.data(), input.size());
        if (hash.hex_digest() != digest) {
            throw std::runtime_error("SHA-256 mismatch for " + std::to_string(input.size()) + " bytes");
        }
    };
    expect("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    expect("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    expect(std::string(55, 'a'), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    expect(std::string(56, 'a'), "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
    expect(std::string(63, 'a'), "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34");
    expect(std::string(64, 'a'), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
}

void test_store() {
    TempDirectory directory;
    const auto source = directory.path / "cover.png";
    const auto media = directory.path / "one" / "two" / "media" / "";
    const auto bytes = image_bytes();
    write_file(source, bytes);

    const auto stored = pluteus::media::store(media, source);
    if (stored.extension != "png" || stored.bytes != bytes.size() ||
        stored.sha256 != kImageDigest) {
        throw std::runtime_error("import reported incorrect media metadata");
    }
    const auto destination = media / pluteus::media::relative_path(stored.sha256, stored.extension);
    expect_copy(destination, bytes);
#ifndef _WIN32
    const auto others = fs::perms::group_all | fs::perms::others_all;
    for (const auto& path : {destination, destination.parent_path(), media / ""}) {
        if ((fs::status(path).permissions() & others) != fs::perms::none) {
            throw std::runtime_error("managed media is accessible to other users");
        }
    }
#endif

    fs::last_write_time(destination, fs::file_time_type::clock::now() - std::chrono::hours(24));
    const auto original_time = fs::last_write_time(destination);
    if (pluteus::media::store(media, source).sha256 != stored.sha256 ||
        fs::last_write_time(destination) != original_time) {
        throw std::runtime_error("re-import did not reuse the intact managed copy");
    }

    write_file(destination, "damaged");
    pluteus::media::store(media, source);
    expect_copy(destination, bytes);
}

template <typename Action>
void expect_error(pluteus::ErrorCode code, Action action, const char* what) {
    try {
        action();
    } catch (const pluteus::Error& error) {
        if (error.code() == code) {
            return;
        }
    }
    throw std::runtime_error(what);
}

void test_formats() {
    TempDirectory directory;
    const auto media = directory.path / "media";
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"jpg", std::string_view("\xFF\xD8\xFF\xE0", 4)},
        {"png", "\x89PNG\r\n\x1A\n"},
        {"gif", "GIF89a"},
        {"webp", std::string_view("RIFF\x04\x00\x00\x00WEBP", 12)},
        {"bmp", "BMxx"},
    };
    for (const auto& [extension, bytes] : cases) {
        const auto source = directory.path / ("image." + std::string(extension));
        write_file(source, bytes);
        if (pluteus::media::store(media, source).extension != extension) {
            throw std::runtime_error("image signature was not recognized");
        }
    }

    const auto text = directory.path / "notes.txt";
    write_file(text, "not an image");
    expect_error(pluteus::ErrorCode::UnsupportedFormat,
                 [&] { pluteus::media::store(media, text); },
                 "unsupported data was imported");
    expect_error(pluteus::ErrorCode::Corrupt,
                 [] { pluteus::media::relative_path("../escape", "png"); },
                 "invalid digest was accepted");
    expect_error(pluteus::ErrorCode::Corrupt,
                 [] { pluteus::media::relative_path(kImageDigest, "exe"); },
                 "invalid extension was accepted");
}

void test_relative_root() {
    TempDirectory directory;
    const auto source = directory.path / "cover.png";
    write_file(source, image_bytes());
    struct RestoreDirectory {
        fs::path path = fs::current_path();
        ~RestoreDirectory() {
            std::error_code ignored;
            fs::current_path(path, ignored);
        }
    } restore;
    fs::current_path(directory.path);
    const auto stored = pluteus::media::store("media", "cover.png");
    const auto relative = pluteus::media::relative_path(stored.sha256, stored.extension);
    expect_copy("media" / relative, image_bytes());
}

bool make_link(const fs::path& target, const fs::path& path, bool directory) {
#ifdef _WIN32
    const DWORD flags = directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    if (CreateSymbolicLinkW(path.c_str(), target.c_str(),
                            flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        return true;
    }
    const auto error = GetLastError();
    if (error == ERROR_PRIVILEGE_NOT_HELD) {
        std::cerr << "media test: symlink fixture requires Windows symlink privileges\n";
        return false;
    }
    throw std::system_error(static_cast<int>(error), std::system_category(),
                            "could not create media test symlink");
#else
    if (directory) {
        fs::create_directory_symlink(target, path);
    } else {
        fs::create_symlink(target, path);
    }
    return true;
#endif
}

void test_managed_links() {
    TempDirectory directory;
    const auto source = directory.path / "cover.png";
    const auto media = directory.path / "media";
    const auto outside = directory.path / "outside";
    const auto bytes = image_bytes();
    write_file(source, bytes);
    fs::create_directory(media);
    fs::create_directory(outside);
    const auto relative = pluteus::media::relative_path(kImageDigest, "png");
    const auto destination = media / relative;
    const auto outside_file = outside / relative.filename();
    if (!make_link(outside, destination.parent_path(), true)) {
        return;
    }
    write_file(outside_file, bytes);
    if (pluteus::media::probe_readable(destination) || pluteus::media::hash_file(destination)) {
        throw std::runtime_error("read followed a managed shard symlink");
    }
    const auto expect_rejected = [&] {
        try {
            pluteus::media::store(media, source);
        } catch (const pluteus::Error& error) {
            if (error.code() == pluteus::ErrorCode::Io) {
                return;
            }
            throw;
        }
        throw std::runtime_error("store followed a managed shard symlink");
    };
    expect_rejected();
    expect_copy(outside_file, bytes);
    fs::remove(outside_file);
    expect_rejected();
    if (fs::exists(outside_file)) {
        throw std::runtime_error("store published outside the media root");
    }
    fs::remove(destination.parent_path());
    fs::create_directory(destination.parent_path());
    if (!make_link(source, destination, false)) {
        return;
    }
    if (pluteus::media::hash_file(destination)) {
        throw std::runtime_error("hash followed a managed file symlink");
    }
    pluteus::media::store(media, source);
    if (!fs::is_regular_file(fs::symlink_status(destination))) {
        throw std::runtime_error("store did not replace a managed file symlink");
    }
    expect_copy(destination, bytes);
    expect_copy(source, bytes);
}

void test_linked_ancestor_state() {
    TempDirectory directory;
    const auto target = directory.path / "target";
    const auto file = directory.path / "media" / pluteus::media::relative_path(kImageDigest, "png");
    const auto expect_unavailable = [&](const char* what) {
        if (pluteus::media::probe_file_state(file) != pluteus::ImageFileState::Unavailable) {
            throw std::runtime_error(what);
        }
    };
    for (const auto& link : {file.parent_path().parent_path(), file.parent_path()}) {
        fs::create_directory(target);
        if (!make_link(target, link, true)) {
            return;
        }
        expect_unavailable("a linked managed directory was not unavailable");
        fs::remove(target);
        expect_unavailable("a dangling managed directory link was not unavailable");
        fs::remove(link);
        fs::create_directory(link);
    }
}

} // namespace

int main() {
    try {
        test_sha256();
        test_store();
        test_formats();
        test_relative_root();
        test_managed_links();
        test_linked_ancestor_state();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "media test: " << error.what() << '\n';
        return 1;
    }
}
