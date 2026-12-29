#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <sqlite3.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/resource.h>
#endif
#endif

namespace {

struct Result {
    int exit_code;
    std::string output;
    std::string error;
};

std::string read_file(std::FILE* file) {
    if (std::fflush(file) != 0 || std::fseek(file, 0, SEEK_SET) != 0) {
        throw std::runtime_error("could not rewind captured output");
    }
    std::string contents;
    char buffer[4096];
    while (const auto count = std::fread(buffer, 1, sizeof buffer, file)) {
        contents.append(buffer, count);
    }
    if (std::ferror(file)) {
        throw std::runtime_error("could not read captured output");
    }
    return contents;
}

std::string normalize_newlines(std::string value) {
    for (std::size_t index = 0; (index = value.find("\r\n", index)) != std::string::npos;) {
        value.erase(index, 1);
    }
    return value;
}

#ifdef _WIN32

std::wstring widen(const std::string& value) {
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1,
                                           nullptr, 0);
    if (length <= 0) {
        throw std::runtime_error("could not decode CLI argument");
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, result.data(),
                             length)) {
        throw std::runtime_error("could not decode CLI argument");
    }
    result.resize(static_cast<std::size_t>(length - 1));
    return result;
}

std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t ch : value) {
        if (ch == L'\\') {
            ++slashes;
        } else if (ch == L'\"') {
            result.append(slashes * 2 + 1, L'\\');
            result.push_back(ch);
            slashes = 0;
        } else {
            result.append(slashes, L'\\');
            result.push_back(ch);
            slashes = 0;
        }
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'\"');
    return result;
}

HANDLE inherited_handle(std::FILE* file) {
    const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)));
    if (handle == INVALID_HANDLE_VALUE ||
        !SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
        throw std::runtime_error("could not make capture file inheritable");
    }
    return handle;
}

Result run_process(const std::wstring& executable, std::wstring command_line,
                   HANDLE stdout_handle, DWORD creation_flags,
                   const std::filesystem::path& directory = {},
                   const std::vector<std::string>& environment = {}) {
    std::wstring environment_block;
    if (!environment.empty()) {
        std::vector<std::wstring> variables;
        for (const auto& variable : environment) {
            variables.push_back(widen(variable));
        }
        if (const auto* root = _wgetenv(L"SystemRoot")) {
            variables.push_back(std::wstring(L"SYSTEMROOT=") + root);
        }
        // The test environment uses uppercase variable names.
        std::sort(variables.begin(), variables.end());
        for (const auto& variable : variables) {
            environment_block.append(variable);
            environment_block.push_back(L'\0');
        }
        creation_flags |= CREATE_UNICODE_ENVIRONMENT;
    }
    std::FILE* error_capture = std::tmpfile();
    if (!error_capture) {
        throw std::runtime_error("could not create stderr capture file");
    }
    const auto error_handle = inherited_handle(error_capture);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = stdout_handle ? stdout_handle : error_handle;
    startup.hStdError = error_handle;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                        creation_flags, environment.empty() ? nullptr : environment_block.data(),
                        directory.empty() ? nullptr : directory.c_str(),
                        &startup, &process)) {
        std::fclose(error_capture);
        throw std::runtime_error("could not start CLI process");
    }
    CloseHandle(process.hThread);
    const auto wait_result = WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exit_code = 0;
    const bool got_exit_code =
        wait_result == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hProcess);
    if (!got_exit_code) {
        std::fclose(error_capture);
        throw std::runtime_error("could not wait for CLI process");
    }
    Result result{static_cast<int>(exit_code), {}, read_file(error_capture)};
    std::fclose(error_capture);
    return result;
}

std::wstring cli_command_line(const std::wstring& executable,
                              const std::vector<std::string>& arguments) {
    auto command_line = quote(executable);
    for (const auto& argument : arguments) {
        command_line.push_back(L' ');
        command_line.append(quote(widen(argument)));
    }
    return command_line;
}

void check_console_output(const std::wstring& executable, std::wstring command_line,
                          std::initializer_list<std::wstring_view> expected_lines) {
    const UINT original_code_page = GetConsoleOutputCP();
    constexpr UINT test_code_page = 437;
    if (original_code_page == 0 || !SetConsoleOutputCP(test_code_page)) {
        throw std::runtime_error("could not set the private console output code page");
    }

    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const auto handle = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, &security, CONSOLE_TEXTMODE_BUFFER, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("could not create the test console screen buffer");
    }
    const std::unique_ptr<void, decltype(&CloseHandle)> buffer(handle, CloseHandle);
    const auto result = run_process(executable, std::move(command_line), buffer.get(), 0);
    const UINT final_code_page = GetConsoleOutputCP();
    if (!SetConsoleOutputCP(original_code_page)) {
        throw std::runtime_error("could not restore the private console output code page");
    }
    if (result.exit_code != 0 || !result.error.empty()) {
        throw std::runtime_error("CLI failed with console stdout: " + result.error);
    }
    if (final_code_page != test_code_page) {
        throw std::runtime_error("CLI changed the console output code page");
    }

    SHORT row = 0;
    for (const auto expected : expected_lines) {
        std::wstring actual(expected.size(), L'\0');
        DWORD count = 0;
        if (!ReadConsoleOutputCharacterW(buffer.get(), actual.data(),
                                         static_cast<DWORD>(actual.size()), {0, row++}, &count) ||
            count != actual.size() || actual != expected) {
            throw std::runtime_error("CLI did not write the expected Unicode console text");
        }
    }
}

void run_in_private_console(const std::wstring& self, const std::wstring& executable) {
    const auto result = run_process(self, quote(self) + L" --private-console " + quote(executable),
                                    nullptr, CREATE_NEW_CONSOLE);
    if (result.exit_code != 0) {
        throw std::runtime_error("private console test failed: " + result.error);
    }
}

#else

Result run_cli(const std::filesystem::path& executable, int stdout_fd,
               std::FILE* stdout_capture, const std::vector<std::string>& arguments = {},
               bool limit_address_space = false, const std::filesystem::path& directory = {},
               std::vector<std::string> environment = {}) {
    if (!environment.empty()) {
        // Keep the child environment isolated without losing coverage profiles.
        if (const char* profile = std::getenv("LLVM_PROFILE_FILE"); profile && *profile) {
            environment.push_back(std::string("LLVM_PROFILE_FILE=") + profile);
        }
    }
    std::vector<char*> envp;
    for (auto& variable : environment) {
        envp.push_back(variable.data());
    }
    envp.push_back(nullptr);
    std::FILE* error_capture = std::tmpfile();
    if (!error_capture) {
        throw std::runtime_error("could not create stderr capture file");
    }
    const pid_t child = fork();
    if (child < 0) {
        std::fclose(error_capture);
        throw std::runtime_error("could not fork CLI process");
    }
    if (child == 0) {
        if ((!directory.empty() && chdir(directory.c_str()) != 0) ||
            dup2(stdout_fd, STDOUT_FILENO) < 0 ||
            dup2(fileno(error_capture), STDERR_FILENO) < 0) {
            _exit(126);
        }
#ifdef __linux__
        if (limit_address_space) {
            const struct rlimit limit{64 * 1024 * 1024, 64 * 1024 * 1024};
            if (setrlimit(RLIMIT_AS, &limit) != 0) {
                _exit(126);
            }
        }
#else
        (void)limit_address_space;
#endif
        std::vector<std::string> values;
        values.reserve(arguments.size() + 1);
        values.push_back(executable.string());
        values.insert(values.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        argv.reserve(values.size() + 1);
        for (auto& value : values) {
            argv.push_back(value.data());
        }
        argv.push_back(nullptr);
        if (environment.empty()) {
            execv(executable.c_str(), argv.data());
        } else {
            execve(executable.c_str(), argv.data(), envp.data());
        }
        _exit(127);
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            std::fclose(error_capture);
            throw std::runtime_error("could not wait for CLI process");
        }
    }
    const int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    Result result{exit_code, {}, read_file(error_capture)};
    if (stdout_capture) {
        result.output = read_file(stdout_capture);
    }
    std::fclose(error_capture);
    return result;
}

#ifdef __linux__
void check_full_device(const std::filesystem::path& executable,
                       const std::vector<std::string>& arguments) {
    const int full = open("/dev/full", O_WRONLY | O_CLOEXEC);
    if (full < 0) {
        throw std::runtime_error("could not open /dev/full");
    }
    const auto result = run_cli(executable, full, nullptr, arguments);
    close(full);
    if (result.exit_code != 1 ||
        result.error.find("could not write to stdout") == std::string::npos) {
        throw std::runtime_error("unexpected CLI result for /dev/full (exit " +
                                 std::to_string(result.exit_code) + "):\n" + result.error);
    }
}
#endif

void check_broken_pipe(const std::filesystem::path& executable,
                       const std::vector<std::string>& arguments) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        throw std::runtime_error("could not create broken-pipe test");
    }
    close(pipe_fds[0]);
    const auto result = run_cli(executable, pipe_fds[1], nullptr, arguments);
    close(pipe_fds[1]);
    if (result.exit_code != 1 ||
        result.error.find("could not write to stdout") == std::string::npos) {
        throw std::runtime_error("unexpected CLI result for a broken pipe (exit " +
                                 std::to_string(result.exit_code) + "):\n" + result.error);
    }
}

#endif

#ifdef _WIN32
using Executable = std::wstring;
#else
using Executable = std::filesystem::path;
#endif

std::string path_utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

Result run_captured(const Executable& executable, const std::vector<std::string>& arguments,
                    bool limit_address_space = false, const std::filesystem::path& directory = {},
                    const std::vector<std::string>& environment = {}) {
    std::FILE* output_capture = std::tmpfile();
    if (!output_capture) {
        throw std::runtime_error("could not create stdout capture file");
    }
#ifdef _WIN32
    (void)limit_address_space;
    const auto output_handle = inherited_handle(output_capture);
    auto result = run_process(executable, cli_command_line(executable, arguments), output_handle,
                              CREATE_NO_WINDOW, directory, environment);
    result.output = read_file(output_capture);
#else
    const auto result = run_cli(executable, fileno(output_capture), output_capture, arguments,
                                limit_address_space, directory, environment);
#endif
    std::fclose(output_capture);
    return result;
}

struct TemporaryDirectory {
    std::filesystem::path path;

    TemporaryDirectory() {
        const auto parent = std::filesystem::temp_directory_path();
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            path = parent / ("pluteus-cli-test-" + std::to_string(seed) + "-" +
                             std::to_string(attempt));
            std::error_code error;
            if (std::filesystem::create_directory(path, error)) {
                return;
            }
            if (error && error != std::errc::file_exists) {
                throw std::filesystem::filesystem_error("create test directory", path, error);
            }
        }
        throw std::runtime_error("could not create a unique test directory");
    }

    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

void expect_success(const Result& result, std::string_view expected,
                    std::string_view context) {
    const auto output = normalize_newlines(result.output);
    if (result.exit_code != 0 || output.find(expected) == std::string::npos ||
        !result.error.empty()) {
        throw std::runtime_error(std::string(context) + " did not produce expected output");
    }
}

void check_output(const Executable& executable, const std::vector<std::string>& arguments,
                 std::string_view expected, std::string_view context) {
    expect_success(run_captured(executable, arguments), expected, context);
#if defined(__linux__) && !defined(_WIN32)
    check_full_device(executable, arguments);
#endif
}

void expect_library(const Executable& executable, const std::vector<std::string>& arguments,
                    const std::vector<std::string>& environment,
                    const std::filesystem::path& directory,
                    const std::filesystem::path& selected,
                    std::initializer_list<std::filesystem::path> unselected,
                    std::string_view context) {
    expect_success(run_captured(executable, arguments, false, directory, environment), "",
                   context);
    if (!std::filesystem::is_regular_file(selected / "catalog.db")) {
        throw std::runtime_error(std::string(context) + " did not create the expected catalog");
    }
    for (const auto& candidate : unselected) {
        if (std::filesystem::exists(candidate)) {
            throw std::runtime_error(std::string(context) + " created an unselected library");
        }
    }
}

void test_library_selection(const Executable& executable, const std::filesystem::path& directory) {
#ifdef _WIN32
    const auto platform_root = directory / "local-app-data";
    const auto platform_library = platform_root / "pluteus";
    const auto platform_env = "LOCALAPPDATA=" + path_utf8(platform_root);
    expect_library(executable, {"list"}, {platform_env}, directory, platform_library, {},
                   "LOCALAPPDATA fallback");
    const auto unused_root = directory / "unused-local-app-data";
    const auto unused_platform = unused_root / "pluteus";
    const auto unused_env = "LOCALAPPDATA=" + path_utf8(unused_root);
#else
    const auto home = directory / "home";
    const auto xdg = directory / "xdg";
    const auto home_library = home / ".local/share/pluteus";
    const auto xdg_library = xdg / "pluteus";
    const auto home_env = "HOME=" + path_utf8(home);
    expect_library(executable, {"list"}, {home_env, "XDG_DATA_HOME=" + path_utf8(xdg)},
                   directory, xdg_library, {home_library}, "XDG_DATA_HOME precedence");
    expect_library(executable, {"list"}, {home_env, "XDG_DATA_HOME=relative-xdg"}, directory,
                   home_library, {directory / "relative-xdg"}, "HOME fallback for relative XDG");
    const auto unused_root = directory / "unused-xdg";
    const auto unused_platform = unused_root / "pluteus";
    const auto unused_env = "XDG_DATA_HOME=" + path_utf8(unused_root);
#endif
    const auto env_library = directory / std::filesystem::path(u8"env-\u03A9");
    const auto unused_library = directory / "unused-env";
    const auto explicit_library = directory / "explicit";
    expect_library(executable, {"list"}, {unused_env, "PLUTEUS_LIBRARY=" + path_utf8(env_library)},
                   directory, env_library, {unused_platform}, "PLUTEUS_LIBRARY precedence");
    expect_library(executable, {"--library", path_utf8(explicit_library), "list"},
                   {unused_env, "PLUTEUS_LIBRARY=" + path_utf8(unused_library)}, directory,
                   explicit_library, {unused_library, unused_platform}, "--library precedence");
}

void expect_usage(const Executable& executable, const std::vector<std::string>& arguments,
                  const std::filesystem::path& directory, std::string_view guidance = {}) {
    const auto result = run_captured(executable, arguments, false, directory);
    if (result.exit_code != 2) {
        throw std::runtime_error("invalid CLI arguments did not return usage status 2");
    }
    if (result.error.find(guidance) == std::string::npos) {
        throw std::runtime_error("usage error did not include expected guidance: " + result.error);
    }
}

void test_invalid_arguments(const Executable& executable,
                            const std::filesystem::path& directory) {
    const auto missing = directory / "missing";
    const auto missing_arg = path_utf8(missing);
    for (const auto& command :
         std::vector<std::vector<std::string>>{{"--library", missing_arg, "help"},
                                                {"--library", missing_arg, "--help"}}) {
        const auto result = run_captured(executable, command);
        expect_success(result, "Usage: pluteus", "side-effect-free help");
        if (std::filesystem::exists(missing)) {
            throw std::runtime_error("help created the missing library directory");
        }
    }

    for (const auto* value : {"--help", "-h", "help", "--library"}) {
        expect_usage(executable, {"--library", value}, directory);
        if (std::filesystem::exists(directory / value)) {
            throw std::runtime_error("--library with an invalid value created a directory");
        }
    }

    expect_usage(executable, {"--library", missing_arg, "add", "--type", "book", "--title",
                              "--creator", "--creator", "Artist"}, directory);
    expect_usage(executable, {"--library", missing_arg, "add", "--type", "book", "--title",
                              "--help", "--creator", "Artist"}, directory);
    expect_usage(executable, {"--library", missing_arg, "image", "remove"}, directory,
                 "image remove IMAGE_ID");
    expect_usage(executable, {"--library", missing_arg, "image", "remove", "1", "extra"},
                 directory, "image remove IMAGE_ID");
    expect_usage(executable, {"--library", missing_arg, "image", "remove", "not-an-id"},
                 directory, "image remove requires a valid IMAGE_ID");
    expect_usage(executable, {"--library", missing_arg, "image", "add", "1", "-photo.jpg",
                              "--unknown"}, directory, "usage: image add ID FILE [--cover]");
    for (const auto* filename : {"", "--cover", "--cover=yes", "--help", "-h", "--library",
                                 "--library=other", "--rehash", "--type", "--title=x",
                                 "--rehahs", "-x", "--unknown=value",
                                 "/", "photos/", ".", "..", "photos/.", "photos/..",
#ifdef _WIN32
                                 "C:", "photos\\", "photos\\..",
#endif
         }) {
        expect_usage(executable, {"--library", missing_arg, "image", "add", "1", filename},
                     directory, "FILE must end in a filename other than '.' or '..' and must "
                                "not start with '-'. Use './' before a dash-prefixed filename.");
    }
    expect_usage(executable, {"--library", missing_arg, "check", "--unknown"}, directory);
    if (std::filesystem::exists(missing)) {
        throw std::runtime_error("malformed arguments created the missing library directory");
    }

    for (const bool directory_exists : {false, true}) {
        if (directory_exists) {
            std::filesystem::create_directory(missing);
        }
        const auto result = run_captured(executable, {"--library", missing_arg, "check"});
        if (result.exit_code != 1 ||
            result.error.find("requires an existing catalog.db and does not create one") ==
                std::string::npos ||
            std::filesystem::exists(missing) != directory_exists ||
            std::filesystem::exists(missing / "catalog.db")) {
            throw std::runtime_error("check did not handle a missing catalog: " + result.error);
        }
    }

    std::filesystem::create_directory(missing / "catalog.db");
    const auto blocked = run_captured(executable, {"--library", missing_arg, "list"});
    if (blocked.exit_code != 1 ||
        blocked.error.find("file or database I/O error") == std::string::npos ||
        blocked.error.find("its database file is read-only") == std::string::npos ||
        blocked.error.find("copy the entire library to a writable directory") ==
            std::string::npos ||
        blocked.error.find("'pluteus check' requires") != std::string::npos) {
        throw std::runtime_error("writable open did not offer conditional recovery: " +
                                 blocked.error);
    }

    const auto library = directory / "existing";
    const auto library_arg = path_utf8(library);
    const std::vector<std::string> prefix{"--library", library_arg};
    expect_success(run_captured(executable,
                                {"--library", library_arg, "add", "--type", "book", "--title",
                                 "Original", "--creator", "Author"}),
                   "Added item 1.", "add");
    const auto before = run_captured(executable, {prefix[0], prefix[1], "list"});
    expect_success(before, "Original", "initial list");
    expect_usage(executable, {"--library", library_arg, "add", "--type", "book", "--title",
                              "--creator", "--creator", "Artist"}, directory);
    expect_usage(executable, {"--library", library_arg, "add", "--type=book", "--title",
                              "--creator=Wrong", "--creator=Artist"}, directory);
    for (const auto* flag : {"--help", "-h", "--library", "--library=elsewhere"}) {
        expect_usage(executable, {"--library", library_arg, "add", "--type", "book", "--title",
                                  flag, "--creator", "Artist"}, directory);
    }
    const auto after = run_captured(executable, {prefix[0], prefix[1], "list"});
    expect_success(after, "Original", "list after invalid arguments");
    if (normalize_newlines(before.output) != normalize_newlines(after.output)) {
        throw std::runtime_error("malformed add changed an existing catalog");
    }

    expect_success(run_captured(executable,
                                {"--library", library_arg, "add", "--type=book",
                                 "--title=--help", "--creator=Artist"}),
                   "Added item 2.", "equals-style add");
    const auto list = run_captured(executable, {prefix[0], prefix[1], "list"});
    expect_success(list, "\t--help \xE2\x80\x94 Artist", "equals-style list");
}

void test_remove(const Executable& executable, const std::filesystem::path& directory) {
    const auto library = path_utf8(directory / "remove");
    expect_success(run_captured(executable, {"--library", library, "add", "--type", "book",
                                            "--title", "Remove me", "--creator", "Author"}),
                   "Added item 1.", "add item for removal");
    const std::vector<std::string> remove{"--library", library, "remove", "1"};
    expect_success(run_captured(executable, remove), "", "remove item");
    expect_success(run_captured(executable, {"--library", library, "list"}),
                   "The catalog is empty.", "list after removal");
    for (const auto* command : {"show", "remove"}) {
        const auto result = run_captured(executable, {"--library", library, command, "1"});
        if (result.exit_code != 1 || !result.output.empty() ||
            result.error.find("item 1: not found") == std::string::npos) {
            throw std::runtime_error(std::string(command) + " did not report the removed item");
        }
    }
}

auto open_test_catalog(const std::filesystem::path& library) {
    const auto database = path_utf8(library / "catalog.db");
    sqlite3* raw_db = nullptr;
    if (sqlite3_open(database.c_str(), &raw_db) != SQLITE_OK) {
        const std::string message = raw_db ? sqlite3_errmsg(raw_db) : "could not allocate database";
        if (raw_db) {
            sqlite3_close(raw_db);
        }
        throw std::runtime_error("could not open test catalog: " + message);
    }
    return std::unique_ptr<sqlite3, decltype(&sqlite3_close)>(raw_db, sqlite3_close);
}

void test_check_version(const Executable& executable, const std::filesystem::path& directory) {
    const auto library = directory / "check-version";
    const auto library_arg = path_utf8(library);
    const std::vector<std::string> list{"--library", library_arg, "list"};
    const std::vector<std::string> check{"--library", library_arg, "check"};
    expect_success(run_captured(executable, list), "", "create version fixture");
    const auto change_schema = [&](const char* sql) {
        const auto db = open_test_catalog(library);
        if (sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("could not update version fixture: ") +
                                     sqlite3_errmsg(db.get()));
        }
    };
    const auto expect_version_error = [&](std::string_view guidance) {
        const auto result = run_captured(executable, check);
        if (result.exit_code != 1 || result.error.find(guidance) == std::string::npos) {
            throw std::runtime_error("check did not explain the unsupported catalog version");
        }
    };
    change_schema("DROP TABLE images; PRAGMA user_version = 1");
    for (const auto* filename : {"photos/..", "--rehahs"}) {
        expect_usage(executable, {"--library", library_arg, "image", "add", "1", filename},
                     directory);
    }
    expect_version_error(
        "close all older Pluteus processes using it before running 'pluteus --library DIR list' "
        "with DIR set to the same library directory");
    expect_success(run_captured(executable, list), "", "migrate older catalog");
    expect_success(run_captured(executable, check), "All media files are present.",
                   "check migrated catalog");
    change_schema("PRAGMA user_version = 999");
    expect_version_error("newer catalogs require a newer Pluteus");
    const auto writable = run_captured(executable, list);
    if (writable.exit_code != 1 ||
        writable.error.find("created by a newer Pluteus") == std::string::npos ||
        writable.error.find("--library DIR list") != std::string::npos) {
        throw std::runtime_error("writable open did not explain the newer catalog version");
    }
}

#ifdef __linux__
void test_read_only_directory(const Executable& executable,
                              const std::filesystem::path& directory) {
    if (::geteuid() == 0) {
        return; // Directory permissions do not restrict root.
    }
    const auto library = directory / "read-only-directory";
    const auto library_arg = path_utf8(library);
    expect_success(run_captured(executable, {"--library", library_arg, "list"}), "",
                   "create read-only fixture");
    const auto expect_journal_error = [&](std::string_view command, std::string_view label) {
        std::filesystem::permissions(library, std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::remove);
        const auto result = run_captured(executable, {"--library", library_arg,
                                                      std::string(command)});
        std::filesystem::permissions(library, std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::add);
        if (result.exit_code != 1 ||
            result.error.find("journal or WAL sidecar files") == std::string::npos ||
            result.error.find("close all applications using the catalog") == std::string::npos) {
            throw std::runtime_error("did not explain the SQLite " + std::string(label) +
                                     " failure: " + result.error);
        }
    };
    // The empty sidecars of a closed catalog may be missing from a copy, so a read-only
    // open must recreate them.
    for (const auto* suffix : {"-wal", "-shm"}) {
        std::filesystem::remove(library / (std::string("catalog.db") + suffix));
    }
    expect_journal_error("check", "WAL");
    {
        const auto db = open_test_catalog(library);
        if (sqlite3_exec(db.get(), "PRAGMA journal_mode = DELETE; DROP TABLE images; "
                                   "PRAGMA user_version = 1",
                         nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("could not create v1 fixture: ") +
                                     sqlite3_errmsg(db.get()));
        }
    }
    // Migrating a v1 catalog needs a rollback journal before WAL is enabled.
    expect_journal_error("list", "rollback journal");

    // Generic open failures from check still mention read-only storage recovery.
    const auto catalog = library / "catalog.db";
    std::filesystem::permissions(catalog, std::filesystem::perms::none);
    const auto unreadable = run_captured(executable, {"--library", library_arg, "check"});
    std::filesystem::permissions(catalog, std::filesystem::perms::owner_read |
                                              std::filesystem::perms::owner_write);
    if (unreadable.exit_code != 1 ||
        unreadable.error.find("If the catalog exists on read-only storage") == std::string::npos ||
        unreadable.error.find("close all applications using the catalog") == std::string::npos) {
        throw std::runtime_error("check did not offer read-only storage guidance: " +
                                 unreadable.error);
    }
}
#endif

#ifdef __linux__
void insert_large_notes(const std::filesystem::path& library) {
    const auto db = open_test_catalog(library);
    char* error = nullptr;
    if (sqlite3_exec(db.get(), "BEGIN", nullptr, nullptr, &error) != SQLITE_OK) {
        const std::string message = error ? error : sqlite3_errmsg(db.get());
        sqlite3_free(error);
        throw std::runtime_error("could not begin large-catalog fixture: " + message);
    }
    sqlite3_stmt* raw_statement = nullptr;
    constexpr auto sql =
        "INSERT INTO items(type, title, creator, release_year, external_id, notes) "
        "VALUES(0, ?, 'Creator', 2025, 'hidden-id', ?)";
    if (sqlite3_prepare_v2(db.get(), sql, -1, &raw_statement, nullptr) != SQLITE_OK) {
        throw std::runtime_error("could not prepare large-catalog fixture");
    }
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw_statement,
                                                                               sqlite3_finalize);
    const std::string notes(128 * 1024, '0');
    for (int index = 1; index <= 768; ++index) {
        std::ostringstream title;
        title << "Title " << std::setw(4) << std::setfill('0') << index;
        if (sqlite3_bind_text(statement.get(), 1, title.str().c_str(), -1, SQLITE_TRANSIENT) !=
                SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 2, notes.data(), static_cast<int>(notes.size()),
                              SQLITE_STATIC) != SQLITE_OK ||
            sqlite3_step(statement.get()) != SQLITE_DONE) {
            throw std::runtime_error("could not insert large-catalog fixture row");
        }
        sqlite3_reset(statement.get());
        sqlite3_clear_bindings(statement.get());
    }
    if (sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, &error) != SQLITE_OK) {
        const std::string message = error ? error : sqlite3_errmsg(db.get());
        sqlite3_free(error);
        throw std::runtime_error("could not commit large-catalog fixture: " + message);
    }
}

void test_large_notes(const Executable& executable, const std::string& library_arg,
                      const std::filesystem::path& library) {
    insert_large_notes(library);
#if defined(__has_feature)
    constexpr bool address_sanitizer_enabled = __has_feature(address_sanitizer);
#elif defined(__SANITIZE_ADDRESS__)
    constexpr bool address_sanitizer_enabled = true;
#else
    constexpr bool address_sanitizer_enabled = false;
#endif
    const auto result = run_captured(executable, {"--library", library_arg, "list"},
                                     !address_sanitizer_enabled);
    std::ostringstream expected;
    for (int index = 1; index <= 768; ++index) {
        expected << index + 1 << "\tBook\tTitle " << std::setw(4) << std::setfill('0') << index
                 << " \xE2\x80\x94 Creator (2025)\n";
    }
    expected << "1\tCD\tUnicode \xCE\xA9 \xF0\x9F\x92\xBF \xE2\x80\x94 Artist (0)\n";
    if (result.exit_code != 0 || normalize_newlines(result.output) != expected.str() ||
        !result.error.empty()) {
        throw std::runtime_error("listing did not return ordered summaries");
    }
}
#endif

void test_image_output(const Executable& executable, const std::filesystem::path& directory) {
    const auto library = directory / std::filesystem::path(u8"images-\u03A9");
    const auto library_arg = path_utf8(library);
    const auto run = [&](std::initializer_list<std::string> command) {
        std::vector<std::string> args{"--library", library_arg};
        args.insert(args.end(), command);
        return run_captured(executable, args, false, directory);
    };
    expect_success(run({"add", "--type=book", "--title=First", "--creator=Author"}),
                   "Added item 1.", "add first item");
    expect_success(run({"add", "--type=book", "--title=With image", "--creator=Author"}),
                   "Added item 2.", "add item for image");
    const auto source = std::filesystem::path(u8"./--cover-\u03A9");
    const auto source_arg = path_utf8(source);
    constexpr char png[] = "\x89PNG\r\n\x1a\ncover";
    {
        std::ofstream file(directory / source, std::ios::binary);
        file.write(png, sizeof(png) - 1);
        file.close();
        if (!file) {
            throw std::runtime_error("could not write PNG fixture");
        }
    }

    const auto unknown_item = run({"image", "add", "42", source_arg});
    if (unknown_item.exit_code != 1 || !unknown_item.output.empty() ||
        unknown_item.error.find("item 42: not found") == std::string::npos) {
        throw std::runtime_error("image add did not report the unknown item");
    }
    expect_success(run({"image", "add", "2", source_arg, "--cover"}), "Added image 1.",
                   "add cover from a Unicode filename");
    const auto media = library / "media";
    std::filesystem::path stored_image;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(media)) {
        if (entry.is_regular_file() && entry.path().extension() == ".png") {
            stored_image = entry.path();
            break;
        }
    }
    if (stored_image.empty()) {
        throw std::runtime_error("could not find the stored image fixture");
    }
    const auto row = "1\tcover\t" + std::to_string(sizeof(png) - 1) + " bytes\t" +
                     path_utf8(stored_image);
    const auto expect_image = [&](std::string_view marker) {
        const auto expected = row + std::string(marker) + "\n";
        expect_success(run({"image", "list", "2"}), expected, "image list");
        expect_success(run({"show", "2"}), "Images:\n" + expected, "image show");
    };
    const auto expect_problem = [&](const Result& result, std::string_view kind) {
        const auto expected = std::string(kind) + "\titem 2\timage 1\t" +
                              path_utf8(stored_image) + "\n";
        if (result.exit_code != 1 || !result.error.empty() ||
            normalize_newlines(result.output).find(expected) == std::string::npos) {
            throw std::runtime_error("media check did not report " + expected);
        }
    };
    expect_image("");
    expect_success(run({"check", "--rehash"}), "All media files are present and intact.",
                   "check intact cover");
    if (!(std::ofstream(stored_image, std::ios::binary) << "damaged")) {
        throw std::runtime_error("could not damage the stored image fixture");
    }
    expect_success(run({"check"}), "All media files are present.", "check without rehash");
    expect_problem(run({"check", "--rehash"}), "damaged");

    if (!std::filesystem::remove(stored_image)) {
        throw std::runtime_error("could not remove the stored image fixture");
    }
    expect_image("\t[missing]");
    expect_problem(run({"check"}), "missing");

    const auto shard = stored_image.parent_path();
    if (!std::filesystem::remove(shard) || !(std::ofstream(shard) << "obstruction")) {
        throw std::runtime_error("could not obstruct the managed shard");
    }
    expect_image("\t[unavailable]");
    const auto blocked = run({"check"});
    expect_problem(blocked, "unreadable");
    expect_problem(run({"check", "--rehash"}), "unreadable");
    if (blocked.output.find("move any obstruction") == std::string::npos) {
        throw std::runtime_error("media check did not explain how to clear the obstruction");
    }
    if (!std::filesystem::remove(shard)) {
        throw std::runtime_error("could not remove the shard obstruction");
    }
    expect_success(run({"image", "add", "2", source_arg}), "Added image 1.", "restore cover");

    const auto photo_source = directory / "photo.jpg";
    constexpr char jpg[] = "\xFF\xD8\xFFphoto";
    {
        std::ofstream file(photo_source, std::ios::binary);
        file.write(jpg, sizeof(jpg) - 1);
        file.close();
        if (!file) {
            throw std::runtime_error("could not write JPEG fixture");
        }
    }
    expect_success(run({"image", "add", "2", path_utf8(photo_source)}), "Added image 2.",
                   "add photo without --cover");
    std::filesystem::path stored_photo;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(media)) {
        if (entry.is_regular_file() && entry.path().extension() == ".jpg") {
            stored_photo = entry.path();
            break;
        }
    }
    if (stored_photo.empty()) {
        throw std::runtime_error("could not find the stored photo fixture");
    }
    const auto photo_row = "2\tphoto\t" + std::to_string(sizeof(jpg) - 1) + " bytes\t" +
                           path_utf8(stored_photo);
    const auto both_rows = row + "\n" + photo_row + "\n";
    expect_success(run({"image", "list", "2"}), both_rows, "list cover and default photo");
    expect_success(run({"show", "2"}), "Images:\n" + both_rows,
                   "show cover and default photo");
    expect_success(run({"image", "remove", "2"}), "", "remove photo by image ID");
    expect_success(run({"image", "list", "2"}), row + "\n", "preserve cover after photo removal");
    if (!std::filesystem::is_regular_file(stored_photo)) {
        throw std::runtime_error("image remove deleted the managed photo");
    }
    expect_success(run({"image", "remove", "1"}), "", "remove image by image ID");
    expect_success(run({"show", "2"}), "With image", "item survives image removal");
    expect_success(run({"image", "list", "2"}), "No images.", "list after image removal");
    if (!std::filesystem::is_regular_file(stored_image)) {
        throw std::runtime_error("image remove deleted the managed copy");
    }
    const auto removed = run({"image", "remove", "1"});
    if (removed.exit_code != 1 || !removed.output.empty() ||
        removed.error.find("image 1: not found") == std::string::npos) {
        throw std::runtime_error("image remove did not report the removed image");
    }
}

void test_cli(const Executable& executable) {
    TemporaryDirectory temporary;
    const auto library = temporary.path / std::filesystem::path(u8"catalog-\u03A9");
    const auto library_arg = path_utf8(library);
    const std::vector<std::string> prefix{"--library", library_arg};
    expect_success(run_captured(executable,
                                {"--library", library_arg, "add", "--type", "cd", "--title",
                                 "Unicode \xCE\xA9 \xF0\x9F\x92\xBF", "--creator", "Artist"}),
                   "Added item 1.", "Unicode add");
    const auto list = std::vector<std::string>{"--library", library_arg, "list"};
    const auto show = std::vector<std::string>{"--library", library_arg, "show", "1"};
    const auto help = std::vector<std::string>{"--library", library_arg, "help"};
    check_output(executable, list, "Unicode \xCE\xA9 \xF0\x9F\x92\xBF", "list");
    check_output(executable, show, "Unicode \xCE\xA9 \xF0\x9F\x92\xBF", "show");
#ifdef _WIN32
    check_console_output(executable, cli_command_line(executable, show), {
        L"ID:          1",
        L"Type:        CD",
        L"Title:       Unicode \u03A9",
    });
#endif
    check_output(executable, help, "Usage: pluteus", "help");
    test_library_selection(executable, temporary.path);
    test_invalid_arguments(executable, temporary.path);
    test_remove(executable, temporary.path);
    test_image_output(executable, temporary.path);
    test_check_version(executable, temporary.path);
#ifdef __linux__
    test_read_only_directory(executable, temporary.path);
#endif
#if !defined(_WIN32)
    check_broken_pipe(executable, list);
#endif
#ifdef __linux__
    test_large_notes(executable, library_arg, library);
#endif
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
#ifdef _WIN32
        if (argc == 3 && std::wstring_view(argv[1]) == L"--private-console") {
            test_cli(argv[2]);
            return EXIT_SUCCESS;
        }
#endif
        if (argc != 2) {
            throw std::runtime_error("expected the CLI executable path");
        }
#ifdef _WIN32
        run_in_private_console(std::filesystem::absolute(argv[0]).wstring(),
                               std::filesystem::absolute(argv[1]).wstring());
#else
        test_cli(std::filesystem::absolute(argv[1]));
#endif
    } catch (const std::exception& error) {
        std::fprintf(stderr, "CLI test failed: %s\n", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
