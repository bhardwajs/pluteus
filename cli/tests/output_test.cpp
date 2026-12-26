#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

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
                   HANDLE stdout_handle, DWORD creation_flags) {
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
                        creation_flags, nullptr, nullptr, &startup, &process)) {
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

void check_normal_output(const std::wstring& executable) {
    std::FILE* output_capture = std::tmpfile();
    if (!output_capture) {
        throw std::runtime_error("could not create stdout capture file");
    }
    const auto output_handle = inherited_handle(output_capture);
    auto result = run_process(executable, quote(executable), output_handle, CREATE_NO_WINDOW);
    result.output = read_file(output_capture);
    std::fclose(output_capture);
    constexpr std::string_view expected =
        "Book: A Book \xE2\x80\x94 An Author (2020)\n"
        "CD: An Album \xE2\x80\x94 An Artist (2021)\n"
        "DVD: A Film \xE2\x80\x94 A Director (2022)\n";
    if (result.exit_code != 0 || normalize_newlines(result.output) != expected ||
        !result.error.empty()) {
        throw std::runtime_error("CLI did not produce the expected UTF-8 output");
    }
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
               std::FILE* stdout_capture) {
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
        if (dup2(stdout_fd, STDOUT_FILENO) < 0 ||
            dup2(fileno(error_capture), STDERR_FILENO) < 0) {
            _exit(126);
        }
        execl(executable.c_str(), executable.c_str(), static_cast<char*>(nullptr));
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

void check_normal_output(const std::filesystem::path& executable) {
    std::FILE* output_capture = std::tmpfile();
    if (!output_capture) {
        throw std::runtime_error("could not create stdout capture file");
    }
    const auto result = run_cli(executable, fileno(output_capture), output_capture);
    std::fclose(output_capture);
    constexpr std::string_view expected =
        "Book: A Book \xE2\x80\x94 An Author (2020)\n"
        "CD: An Album \xE2\x80\x94 An Artist (2021)\n"
        "DVD: A Film \xE2\x80\x94 A Director (2022)\n";
    if (result.exit_code != 0 || normalize_newlines(result.output) != expected ||
        !result.error.empty()) {
        throw std::runtime_error("CLI did not produce the expected UTF-8 output");
    }
}

#ifdef __linux__
void check_full_device(const std::filesystem::path& executable) {
    const int full = open("/dev/full", O_WRONLY | O_CLOEXEC);
    if (full < 0) {
        throw std::runtime_error("could not open /dev/full");
    }
    const auto result = run_cli(executable, full, nullptr);
    close(full);
    if (result.exit_code != 1 ||
        result.error.find("could not write to stdout") == std::string::npos) {
        throw std::runtime_error("CLI did not report the /dev/full write failure");
    }
}
#endif

void check_broken_pipe(const std::filesystem::path& executable) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        throw std::runtime_error("could not create broken-pipe test");
    }
    close(pipe_fds[0]);
    const auto result = run_cli(executable, pipe_fds[1], nullptr);
    close(pipe_fds[1]);
    if (result.exit_code != 1 ||
        result.error.find("could not write to stdout") == std::string::npos) {
        throw std::runtime_error("CLI did not report the broken-pipe write failure");
    }
}

#endif

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
#ifdef _WIN32
        if (argc == 3 && std::wstring_view(argv[1]) == L"--private-console") {
            check_normal_output(argv[2]);
            check_console_output(argv[2], quote(argv[2]), {
                L"Book: A Book \u2014 An Author (2020)",
                L"CD: An Album \u2014 An Artist (2021)",
                L"DVD: A Film \u2014 A Director (2022)",
            });
            return EXIT_SUCCESS;
        }
#endif
        if (argc != 2) {
            throw std::runtime_error("expected the CLI executable path");
        }
#ifdef _WIN32
        run_in_private_console(argv[0], argv[1]);
#else
        const std::filesystem::path executable(argv[1]);
        check_normal_output(executable);
#ifdef __linux__
        check_full_device(executable);
#endif
        check_broken_pipe(executable);
#endif
    } catch (const std::exception& error) {
        std::fprintf(stderr, "CLI output test failed: %s\n", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
