#include "pluteus/c_api.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sstream>
#else
#include <csignal>
#endif

namespace {

constexpr int kFailure = 1;
constexpr int kUsage = 2;

constexpr std::string_view kHelp = R"(Usage: pluteus [--library DIR] [COMMAND]

Commands:
  list                                  List catalog items (default)
  add --type book|cd|dvd --title TITLE --creator NAME
      [--year YEAR] [--external-id ID] [--notes TEXT]
      Use --option=VALUE when VALUE starts with an option name.
  show ID                               Show an item and its images
  remove ID                             Remove an item; its media files are kept
  image add ID FILE [--cover]           Copy an image into the library
  image list ID                         List an item's images
  image remove IMAGE_ID                 Remove an image record; the file is kept
  check [--rehash]                      Report missing or unreadable media (also damaged with --rehash)
  help                                  Show this help

The library is --library DIR, else $PLUTEUS_LIBRARY, else:
  Windows: %LOCALAPPDATA%\pluteus
  Linux:   $XDG_DATA_HOME/pluteus (default ~/.local/share/pluteus)
)";

using Repo = std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)>;
using Args = std::span<char* const>;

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

const char* describe(pluteus_status_t status) {
    switch (status) {
    case PLUTEUS_INVALID_ARGUMENT:
        return "invalid argument";
    case PLUTEUS_OUT_OF_MEMORY:
        return "out of memory";
    case PLUTEUS_OUT_OF_RANGE:
        return "out of range";
    case PLUTEUS_NOT_FOUND:
        return "not found";
    case PLUTEUS_IO_ERROR:
        return "file or database I/O error";
    case PLUTEUS_CORRUPT:
        return "the catalog database is damaged or is not a Pluteus catalog";
    case PLUTEUS_UNSUPPORTED_VERSION:
        return "unsupported catalog version: newer catalogs require a newer Pluteus; "
               "to migrate an older catalog, close all older Pluteus processes using it "
               "before running 'pluteus --library DIR list' with DIR set to the same "
               "library directory";
    case PLUTEUS_UNSUPPORTED_FORMAT:
        return "not a JPEG, PNG, GIF, WebP or BMP image";
    case PLUTEUS_JOURNAL_UNAVAILABLE:
        return "SQLite cannot create the catalog's journal or WAL sidecar files; use a "
               "writable library directory or close all applications using the catalog and "
               "copy the entire library to a writable directory";
    default:
        return "internal error";
    }
}

bool check(pluteus_status_t status, std::string_view operation) {
    if (status == PLUTEUS_OK) {
        return true;
    }
    write_output(std::cerr, "pluteus: ", operation, ": ", describe(status), '\n');
    return false;
}

int usage(std::string_view message) {
    write_output(std::cerr, "pluteus: ", message, "\nRun 'pluteus help' for usage.\n");
    return kUsage;
}

template <typename T>
std::optional<T> parse_number(std::string_view text) {
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

#ifdef _WIN32
std::string utf8_from_wide(const wchar_t* text) {
    const int required = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, nullptr, 0,
                                              nullptr, nullptr);
    if (required <= 0) {
        throw std::runtime_error("text is not valid Unicode");
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, result.data(), required,
                            nullptr, nullptr) != required) {
        throw std::runtime_error("could not convert text to UTF-8");
    }
    result.pop_back();
    return result;
}
#endif

std::optional<std::string> default_library() {
#ifdef _WIN32
    if (const wchar_t* dir = _wgetenv(L"PLUTEUS_LIBRARY"); dir && *dir) {
        return utf8_from_wide(dir);
    }
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA"); local && *local) {
        return utf8_from_wide(local) + "\\pluteus";
    }
    return std::nullopt;
#else
    if (const char* dir = std::getenv("PLUTEUS_LIBRARY"); dir && *dir) {
        return dir;
    }
    // XDG requires an absolute path; relative values are ignored.
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data == '/') {
        return std::string(data) + "/pluteus";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::string(home) + "/.local/share/pluteus";
    }
    return std::nullopt;
#endif
}

const char* type_name(int32_t type) {
    switch (type) {
    case PLUTEUS_MEDIA_BOOK:
        return "Book";
    case PLUTEUS_MEDIA_CD:
        return "CD";
    default:
        return "DVD";
    }
}

std::optional<int32_t> parse_type(std::string_view text) {
    if (text == "book") {
        return PLUTEUS_MEDIA_BOOK;
    }
    if (text == "cd") {
        return PLUTEUS_MEDIA_CD;
    }
    if (text == "dvd") {
        return PLUTEUS_MEDIA_DVD;
    }
    return std::nullopt;
}

int with_library(const std::optional<std::string>& library_override, auto&& operation,
                 bool read_only = false) {
    const auto library = library_override ? library_override : default_library();
    if (!library || library->empty()) {
        return usage("cannot find a library folder; pass --library DIR");
    }
    pluteus_repo_t* raw_repo = nullptr;
    const auto status = read_only ? pluteus_repo_open_read_only(library->c_str(), &raw_repo)
                                  : pluteus_repo_open(library->c_str(), &raw_repo);
    if (status == PLUTEUS_UNSUPPORTED_VERSION && !read_only) {
        // Writable opens migrate older catalogs, so only a newer catalog is refused here.
        write_output(std::cerr, "pluteus: open library ", *library,
                     ": the catalog was created by a newer Pluteus; upgrade Pluteus to open "
                     "it\n");
        return kFailure;
    }
    if (status == PLUTEUS_IO_ERROR) {
        write_output(std::cerr, "pluteus: open library ", *library, ": ", describe(status), ". ",
                     read_only ? "'pluteus check' requires an existing catalog.db and does not "
                                 "create one. "
                               : "",
                     "If the catalog exists on read-only storage or its database file is "
                     "read-only, SQLite may be unable to write the database or create its "
                     "journal or WAL sidecar files: close all applications using the catalog "
                     "and copy the entire library to a writable directory. Make sure the copied "
                     "catalog.db is writable before retrying.\n");
        return kFailure;
    }
    if (!check(status, "open library " + *library)) {
        return kFailure;
    }
    const Repo repo(raw_repo, pluteus_repo_destroy);
    return operation(repo.get());
}

bool is_add_option(std::string_view name) {
    return name == "--type" || name == "--title" || name == "--creator" ||
           name == "--year" || name == "--external-id" || name == "--notes";
}

std::string_view option_name(std::string_view argument) {
    return argument.substr(0, argument.find('='));
}

bool is_help(std::string_view argument) {
    return argument == "help" || argument == "--help" || argument == "-h";
}

bool is_global_option(std::string_view name) {
    return name == "--library" || name == "--help" || name == "-h";
}

bool is_image_filename(std::string_view argument) {
    if (argument.starts_with('-')) {
        return false;
    }
    const auto filename =
        std::filesystem::path(std::u8string(argument.begin(), argument.end())).filename();
    return !filename.empty() && filename != "." && filename != "..";
}

bool is_add_value_option(std::string_view argument) {
    const auto name = option_name(argument);
    return is_add_option(name) || is_global_option(name);
}

int list_items(pluteus_repo_t* repo) {
    uint64_t count = 0;
    if (!check(pluteus_repo_count(repo, &count), "count items")) {
        return kFailure;
    }
    if (count == 0) {
        write_output(std::cout, "The catalog is empty.\n");
    }
    for (uint64_t index = 0; index < count && std::cout; ++index) {
        pluteus_item_summary_t item{};
        if (!check(pluteus_repo_summary_at(repo, index, &item), "read item")) {
            return kFailure;
        }
        write_output(std::cout, item.id, '\t', type_name(item.type), '\t', item.title, " — ",
                     item.creator, " (", item.release_year, ")\n");
    }
    return EXIT_SUCCESS;
}

int add_item(const std::optional<std::string>& library, Args args) {
    std::map<std::string_view, std::string_view> options;
    for (std::size_t index = 1; index < args.size();) {
        const std::string_view argument = args[index];
        const auto equal = argument.find('=');
        const auto name = option_name(argument);
        if (!is_add_option(name)) {
            return usage("unknown option for add: " + std::string(name));
        }
        std::string_view value;
        if (equal != std::string_view::npos) {
            value = argument.substr(equal + 1);
            ++index;
        } else if (index + 1 >= args.size() || is_add_value_option(args[index + 1])) {
            return usage("missing value for " + std::string(name));
        } else {
            value = args[index + 1];
            index += 2;
        }
        if (options.contains(name)) {
            return usage("duplicate option for add: " + std::string(name));
        }
        options[name] = value;
    }
    const auto type = parse_type(options["--type"]);
    if (!type) {
        return usage("add requires --type book, cd or dvd");
    }
    if (!options.contains("--title") || !options.contains("--creator")) {
        return usage("add requires --title and --creator");
    }
    std::optional<int32_t> year = 0;
    if (options.contains("--year")) {
        year = parse_number<int32_t>(options["--year"]);
        if (!year) {
            return usage("--year must be a whole number");
        }
    }
    const std::string title(options["--title"]);
    const std::string creator(options["--creator"]);
    const std::string external_id(options["--external-id"]);
    const std::string notes(options["--notes"]);
    return with_library(library, [&](pluteus_repo_t* repo) {
        uint64_t id = 0;
        if (!check(pluteus_repo_add(repo, *type, title.c_str(), creator.c_str(), *year,
                                    external_id.c_str(), notes.c_str(), &id),
                   "add item")) {
            return kFailure;
        }
        write_output(std::cout, "Added item ", id, ".\n");
        return EXIT_SUCCESS;
    });
}

int list_images(pluteus_repo_t* repo, uint64_t item_id) {
    uint64_t count = 0;
    if (!check(pluteus_image_count(repo, item_id, &count), "count images")) {
        return kFailure;
    }
    if (count == 0) {
        write_output(std::cout, "No images.\n");
    }
    for (uint64_t index = 0; index < count && std::cout; ++index) {
        pluteus_image_view_t image{};
        if (!check(pluteus_image_at(repo, item_id, index, &image), "read image")) {
            return kFailure;
        }
        write_output(std::cout, image.id, '\t',
                     image.role == PLUTEUS_IMAGE_COVER ? "cover" : "photo",
                     '\t', image.bytes, " bytes\t", image.path,
                     image.file_state == PLUTEUS_IMAGE_FILE_MISSING       ? "\t[missing]"
                     : image.file_state == PLUTEUS_IMAGE_FILE_UNAVAILABLE ? "\t[unavailable]"
                                                                          : "",
                     '\n');
    }
    return EXIT_SUCCESS;
}

int show_item(pluteus_repo_t* repo, uint64_t id) {
    pluteus_item_view_t item{};
    if (!check(pluteus_repo_get(repo, id, &item), "item " + std::to_string(id))) {
        return kFailure;
    }
    write_output(std::cout, "ID:          ", item.id, "\nType:        ", type_name(item.type),
                 "\nTitle:       ", item.title, "\nCreator:     ", item.creator,
                 "\nYear:        ", item.release_year, "\nExternal ID: ", item.external_id,
                 "\nNotes:       ", item.notes, "\nImages:\n");
    return list_images(repo, id);
}

int image_command(pluteus_repo_t* repo, Args args, std::uint64_t id) {
    const std::string_view action = args.size() > 1 ? args[1] : "";
    if (action == "add") {
        const bool cover = args.size() == 5 && std::string_view(args[4]) == "--cover";
        uint64_t image_id = 0;
        const auto status = pluteus_image_add_file(
            repo, id, cover ? PLUTEUS_IMAGE_COVER : PLUTEUS_IMAGE_PHOTO, args[3], &image_id);
        if (!check(status, status == PLUTEUS_NOT_FOUND ? "item " + std::to_string(id)
                                                       : std::string("add image ") + args[3])) {
            return kFailure;
        }
        write_output(std::cout, "Added image ", image_id, ".\n");
        return EXIT_SUCCESS;
    }
    if (action == "list") {
        pluteus_item_view_t item{};
        if (!check(pluteus_repo_get(repo, id, &item), "item " + std::to_string(id))) {
            return kFailure;
        }
        return list_images(repo, id);
    }
    if (action == "remove") {
        return check(pluteus_image_remove(repo, id), "image " + std::to_string(id))
                   ? EXIT_SUCCESS
                   : kFailure;
    }
    return kFailure;
}

int check_media(pluteus_repo_t* repo, bool rehash) {
    uint64_t count = 0;
    if (!check(pluteus_repo_check(repo, rehash ? PLUTEUS_CHECK_REHASH : 0, &count),
               "check media")) {
        return kFailure;
    }
    bool needs_path_fix = false;
    bool needs_reimport = false;
    for (uint64_t index = 0; index < count && std::cout; ++index) {
        pluteus_problem_view_t problem{};
        if (!check(pluteus_repo_problem_at(repo, index, &problem), "read problem")) {
            return kFailure;
        }
        const char* kind = problem.kind == PLUTEUS_PROBLEM_MISSING    ? "missing"
                           : problem.kind == PLUTEUS_PROBLEM_MISMATCH ? "damaged"
                                                                      : "unreadable";
        write_output(std::cout, kind, "\titem ", problem.item_id, "\timage ", problem.image_id,
                     '\t', problem.path, '\n');
        needs_path_fix |= problem.kind == PLUTEUS_PROBLEM_UNREADABLE;
        needs_reimport |= problem.kind != PLUTEUS_PROBLEM_UNREADABLE;
    }
    if (count == 0) {
        write_output(std::cout, "All media files are present", rehash ? " and intact" : "", ".\n");
        return EXIT_SUCCESS;
    }
    write_output(std::cout, count, " problem(s).\n");
    if (needs_path_fix) {
        write_output(std::cout, "For unreadable media, move any obstruction out of the managed "
                                "path or correct its permissions before trying to re-import.\n");
    }
    if (needs_reimport) {
        write_output(std::cout, "For missing or damaged media, re-import the original image "
                                "with 'image add' to restore it.\n");
    }
    return kFailure;
}

int run(const std::optional<std::string>& library, Args args) {
    const std::string_view command = args.empty() ? "list" : args[0];
    if (command == "list") {
        if (args.size() > 1) {
            return usage("list takes no arguments");
        }
        return with_library(library, list_items);
    }
    if (command == "add") {
        return add_item(library, args);
    }
    if (command == "show" || command == "remove") {
        const auto id = args.size() == 2 ? parse_number<uint64_t>(args[1]) : std::nullopt;
        if (!id || *id == 0 || *id > std::numeric_limits<int64_t>::max()) {
            return usage(std::string(command) + " requires an item ID");
        }
        return with_library(library, [&](pluteus_repo_t* repo) {
            if (command == "show") {
                return show_item(repo, *id);
            }
            return check(pluteus_repo_remove(repo, *id), "item " + std::to_string(*id))
                       ? EXIT_SUCCESS
                       : kFailure;
        });
    }
    if (command == "image") {
        constexpr std::string_view image_usage =
            "usage: image add ID FILE [--cover], image list ID, or image remove IMAGE_ID";
        if (args.size() < 3) {
            return usage(image_usage);
        }
        const std::string_view action = args[1];
        const auto id = parse_number<uint64_t>(args[2]);
        if (!id || *id == 0 || *id > std::numeric_limits<int64_t>::max()) {
            return usage(action == "remove" ? "image remove requires a valid IMAGE_ID"
                                            : "image command requires a valid item ID");
        }
        if ((action == "add" && args.size() != 4 &&
             !(args.size() == 5 && std::string_view(args[4]) == "--cover")) ||
            (action == "list" && args.size() != 3) ||
            (action == "remove" && args.size() != 3) ||
            (action != "add" && action != "list" && action != "remove")) {
            return usage(image_usage);
        }
        if (action == "add" && !is_image_filename(args[3])) {
            return usage("FILE must end in a filename other than '.' or '..' and must not "
                         "start with '-'. Use './' before a dash-prefixed filename.");
        }
        return with_library(library, [&](pluteus_repo_t* repo) {
            return image_command(repo, args, *id);
        });
    }
    if (command == "check") {
        const bool rehash = args.size() == 2 && std::string_view(args[1]) == "--rehash";
        if (args.size() > 2 || (args.size() == 2 && !rehash)) {
            return usage("usage: check [--rehash]");
        }
        return with_library(library, [&](pluteus_repo_t* repo) {
            return check_media(repo, rehash);
        }, true);
    }
    return usage("unknown command: " + std::string(command));
}

int dispatch(Args args) {
    std::optional<std::string> library;
    if (!args.empty() && std::string_view(args[0]) == "--library") {
        if (args.size() < 2 || std::string_view(args[1]).empty() ||
            std::string_view(args[1]) == "help" || is_global_option(option_name(args[1]))) {
            return usage("--library requires a directory");
        }
        library = args[1];
        args = args.subspan(2);
    }
    if (!args.empty() && is_help(args[0])) {
        write_output(std::cout, kHelp);
        return EXIT_SUCCESS;
    }
    return run(library, args);
}

int run_cli(int argc, char** argv) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    const auto result = dispatch(Args(argv + 1, static_cast<std::size_t>(argc - 1)));
    if (!std::cout.flush()) {
        write_output(std::cerr, "pluteus: could not write to stdout\n");
        return kFailure;
    }
    return result;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** wide_argv) {
    try {
        std::vector<std::string> storage;
        std::vector<char*> argv;
        storage.reserve(static_cast<std::size_t>(argc));
        argv.reserve(static_cast<std::size_t>(argc));
        for (int index = 0; index < argc; ++index) {
            storage.push_back(utf8_from_wide(wide_argv[index]));
        }
        for (auto& argument : storage) {
            argv.push_back(argument.data());
        }
        return run_cli(argc, argv.data());
    } catch (const std::exception& error) {
        write_output(std::cerr, "pluteus: ", error.what(), '\n');
        return kFailure;
    }
}
#else
int main(int argc, char** argv) {
    return run_cli(argc, argv);
}
#endif
