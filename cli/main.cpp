#include "pluteus/c_api.h"

#include <cstdlib>
#include <iostream>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#else
#include <csignal>
#endif

namespace {

#ifdef _WIN32
bool write_console(HANDLE handle, std::string_view text) {
    if (text.empty()) {
        return true;
    }
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const auto size = static_cast<int>(text.size());
    const int required =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (required <= 0) {
        return false;
    }
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(),
                            required) != required) {
        return false;
    }
    for (std::size_t offset = 0; offset < wide.size();) {
        auto length = std::min<std::size_t>(16384, wide.size() - offset);
        if (const auto last = wide[offset + length - 1]; last >= 0xD800 && last <= 0xDBFF) {
            --length; // Keep UTF-16 surrogate pairs together across writes.
        }
        DWORD written = 0;
        if (!WriteConsoleW(handle, wide.data() + offset, static_cast<DWORD>(length), &written,
                           nullptr) ||
            written != length) {
            return false;
        }
        offset += length;
    }
    return true;
}
#endif

void write_output(std::ostream& stream, const auto&... parts) {
    if (!stream) {
        return;
    }
#ifdef _WIN32
    const auto handle = GetStdHandle(&stream == &std::cout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(handle, &mode)) {
        std::ostringstream message;
        (message << ... << parts);
        if (!message || !write_console(handle, message.view())) {
            stream.setstate(std::ios::badbit);
        }
        return;
    }
#endif
    (stream << ... << parts);
}

bool check(pluteus_status_t status, const char* operation) {
    if (status == PLUTEUS_OK) {
        return true;
    }
    write_output(std::cerr, operation, " failed (status ", status, ")\n");
    return false;
}

int run_demo() {
    pluteus_repo_t* raw_repo = nullptr;
    if (!check(pluteus_repo_create(&raw_repo), "Create catalog")) {
        return EXIT_FAILURE;
    }
    const std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)> repo(
        raw_repo, pluteus_repo_destroy);
    if (!check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_BOOK, "A Book", "An Author", 2020,
                                nullptr, nullptr, nullptr), "Add book") ||
        !check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_CD, "An Album", "An Artist", 2021,
                                nullptr, nullptr, nullptr), "Add album") ||
        !check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_DVD, "A Film", "A Director", 2022,
                                nullptr, nullptr, nullptr), "Add film")) {
        return EXIT_FAILURE;
    }
    uint64_t count = 0;
    if (!check(pluteus_repo_count(repo.get(), &count), "Count catalog items")) {
        return EXIT_FAILURE;
    }
    for (uint64_t index = 0; index < count && std::cout; ++index) {
        pluteus_item_view_t item{};
        if (!check(pluteus_repo_item_at(repo.get(), index, &item), "Read catalog item")) {
            return EXIT_FAILURE;
        }
        const char* type = item.type == PLUTEUS_MEDIA_BOOK ? "Book" :
                           item.type == PLUTEUS_MEDIA_CD ? "CD" : "DVD";
        write_output(std::cout, type, ": ", item.title, " — ", item.creator, " (",
                     item.release_year, ")\n");
    }
    return EXIT_SUCCESS;
}

} // namespace

int main() {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    const auto result = run_demo();
    if (!std::cout.flush()) {
        write_output(std::cerr, "pluteus: could not write to stdout\n");
        return EXIT_FAILURE;
    }
    return result;
}
