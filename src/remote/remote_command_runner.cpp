#include "remote/remote_command_runner.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace textlt {
namespace {

#ifndef _WIN32
std::string JoinShellCommand(const std::vector<std::string>& args) {
    std::string command;
    for (const std::string& arg : args) {
        if (!command.empty()) {
            command += ' ';
        }
        command += RemoteCommandRunner::ShellQuote(arg);
    }
    return command;
}

int DecodeSystemExitCode(int result) {
    if (result == -1) {
        return -1;
    }
    if (WIFEXITED(result)) {
        return WEXITSTATUS(result);
    }
    if (WIFSIGNALED(result)) {
        return 128 + WTERMSIG(result);
    }
    return result;
}
#endif

#ifdef _WIN32
std::wstring WindowsWide(const std::string& value) {
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, nullptr, 0);
    if (!length) return {};
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, wide.data(), length);
    wide.pop_back();
    return wide;
}

std::string WindowsFailure(const std::string& operation, DWORD code) {
    return operation + " (Windows error " + std::to_string(code) + "): " +
        std::system_category().message(static_cast<int>(code));
}

// Search the process PATH and the system directory without implicitly
// searching the current document directory for a bare executable name.
std::wstring ResolveExecutable(const std::wstring& name, DWORD& error) {
    std::wstring directories;
    if (name.find_first_of(L"\\/:") == std::wstring::npos) {
        directories.resize(GetEnvironmentVariableW(L"PATH", nullptr, 0));
        DWORD count = GetEnvironmentVariableW(L"PATH", directories.data(),
                                               static_cast<DWORD>(directories.size()));
        directories.resize(count < directories.size() ? count : 0);
        wchar_t system[MAX_PATH];
        count = GetSystemDirectoryW(system, MAX_PATH);
        if (count && count < MAX_PATH) {
            if (!directories.empty()) directories += L';';
            directories.append(system, count);
        }
        if (directories.empty()) {
            error = ERROR_FILE_NOT_FOUND;
            return {};
        }
    }
    std::wstring path(32768, L'\0');
    const DWORD length = SearchPathW(directories.empty() ? nullptr : directories.c_str(),
                                     name.c_str(), L".exe", static_cast<DWORD>(path.size()),
                                     path.data(), nullptr);
    if (!length || length >= path.size()) {
        error = length ? ERROR_FILENAME_EXCED_RANGE : GetLastError();
        return {};
    }
    path.resize(length);
    return path;
}

std::string WindowsQuoteArgument(const std::string& value) {
    if (value.empty()) {
        return "\"\"";
    }
    if (value.find_first_of(" \t\n\v\"") == std::string::npos) {
        return value;
    }
    std::string result = "\"";
    size_t backslashes = 0;
    for (char ch : value) {
        if (ch == '\\') {
            ++backslashes;
            continue;
        }
        if (ch == '"') {
            result.append(backslashes * 2 + 1, '\\');
            result.push_back('"');
            backslashes = 0;
            continue;
        }
        result.append(backslashes, '\\');
        backslashes = 0;
        result.push_back(ch);
    }
    result.append(backslashes * 2, '\\');
    result.push_back('"');
    return result;
}

std::string WindowsCommandLine(const std::vector<std::string>& args) {
    std::string command;
    for (const std::string& arg : args) {
        if (!command.empty()) {
            command.push_back(' ');
        }
        command += WindowsQuoteArgument(arg);
    }
    return command;
}

void CloseWindowsHandle(HANDLE& handle) {
    if (handle) {
        CloseHandle(handle);
        handle = nullptr;
    }
}

void DrainWindowsPipe(
    HANDLE pipe,
    std::string& destination,
    const RemoteCommandRunner::OutputCallback& callback) {
    while (true) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) || available == 0) {
            return;
        }
        char buffer[4096];
        DWORD read = 0;
        const DWORD requested = std::min<DWORD>(available, sizeof(buffer));
        if (!ReadFile(pipe, buffer, requested, &read, nullptr) || read == 0) {
            return;
        }
        std::string chunk(buffer, buffer + read);
        destination += chunk;
        if (callback) {
            callback(chunk);
        }
    }
}
#else
void IgnoreSigpipeForProcess() {
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction action {};
        action.sa_handler = SIG_IGN;
        sigemptyset(&action.sa_mask);
        sigaction(SIGPIPE, &action, nullptr);
    });
}

void CloseFd(int& fd) {
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

void SetNonBlocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

bool DrainPosixFd(
    int fd,
    std::string& destination,
    const RemoteCommandRunner::OutputCallback& callback) {
    char buffer[4096];
    while (true) {
        const ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count > 0) {
            std::string chunk(buffer, buffer + count);
            destination += chunk;
            if (callback) {
                callback(chunk);
            }
            continue;
        }
        if (count == 0) {
            return false;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return true;
        }
        return false;
    }
}
#endif

} // namespace

RemoteCommandResult RemoteCommandRunner::Run(
    const std::vector<std::string>& args,
    const std::string& stdin_text) const {
#ifdef _WIN32
    return RunStreaming(args, stdin_text, nullptr, {});
#else
    RemoteCommandResult result;
    if (args.empty()) {
        result.error = "No command specified.";
        return result;
    }

    const std::filesystem::path stdout_path = MakeTempPath("textlt-remote-out");
    const std::filesystem::path stderr_path = MakeTempPath("textlt-remote-err");
    const std::filesystem::path stdin_path = MakeTempPath("textlt-remote-in");

    if (!stdin_text.empty() && !WriteTextFile(stdin_path, stdin_text)) {
        result.error = "Cannot write temporary command input.";
        return result;
    }

    std::string command = JoinShellCommand(args);
    if (!stdin_text.empty()) {
        command += " < " + ShellQuote(stdin_path.string());
    }
    command += " > " + ShellQuote(stdout_path.string());
    command += " 2> " + ShellQuote(stderr_path.string());

    result.exit_code = DecodeSystemExitCode(std::system(command.c_str()));
    result.output = ReadTextFile(stdout_path);
    result.error = ReadTextFile(stderr_path);

    std::error_code remove_error;
    std::filesystem::remove(stdout_path, remove_error);
    std::filesystem::remove(stderr_path, remove_error);
    std::filesystem::remove(stdin_path, remove_error);
    return result;
#endif
}

void RemoteCommandControl::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) {
        stop_requested_.store(false);
        process_handle_ = 0;
        group_handle_ = 0;
    }
}

void RemoteCommandControl::RequestStop() {
    stop_requested_.store(true);
    TerminateAttached(false);
}

bool RemoteCommandControl::IsRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return running_;
}

bool RemoteCommandControl::StopRequested() const {
    return stop_requested_.load();
}

void RemoteCommandControl::Attach(
    std::intptr_t process_handle,
    std::intptr_t group_handle) {
    bool stop_now = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        process_handle_ = process_handle;
        group_handle_ = group_handle;
        running_ = true;
        stop_now = stop_requested_.load();
    }
    if (stop_now) {
        TerminateAttached(false);
    }
}

void RemoteCommandControl::Detach() {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
    process_handle_ = 0;
    group_handle_ = 0;
}

void RemoteCommandControl::TerminateAttached(bool force) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || process_handle_ == 0) {
        return;
    }
#ifdef _WIN32
    HANDLE process = reinterpret_cast<HANDLE>(process_handle_);
    HANDLE job = reinterpret_cast<HANDLE>(group_handle_);
    if (job) {
        TerminateJobObject(job, force ? 137 : 130);
    } else if (process) {
        TerminateProcess(process, force ? 137 : 130);
    }
#else
    const pid_t process = static_cast<pid_t>(process_handle_);
    const pid_t group = static_cast<pid_t>(group_handle_);
    const int signal = force ? SIGKILL : SIGTERM;
    if (group > 0) {
        if (kill(-group, signal) == 0 || errno != ESRCH) {
            return;
        }
    }
    kill(process, signal);
#endif
}

RemoteCommandResult RemoteCommandRunner::RunStreaming(
    const std::vector<std::string>& args,
    const std::string& stdin_text,
    const std::atomic<bool>* cancel_requested,
    OutputCallback on_stdout,
    RemoteCommandOptions options,
    RemoteCommandControl* control,
    DuplexCallback exchange) const {
    RemoteCommandResult result;
    if (args.empty()) {
        result.error = "No command specified.";
        return result;
    }
    options.timeout_seconds = std::max(0, options.timeout_seconds);
    options.terminate_grace_ms = std::max(0, options.terminate_grace_ms);
    options.idle_timeout_seconds = std::max(0, options.idle_timeout_seconds);
    const auto started_at = std::chrono::steady_clock::now();
    auto last_activity_at = started_at;
    bool timed_out_for_inactivity = false;

#ifdef _WIN32
    if (args.front().empty() || std::any_of(args.begin(), args.end(), [](const auto& arg) {
            return arg.find('\0') != std::string::npos;
        })) {
        result.error = "Invalid command or argument.";
        return result;
    }
    const auto name = WindowsWide(args.front());
    auto command_line = WindowsWide(WindowsCommandLine(args));
    if (name.empty() || command_line.empty()) {
        result.error = "Cannot convert command arguments from UTF-8.";
        return result;
    }
    DWORD code = ERROR_SUCCESS;
    const auto executable = ResolveExecutable(name, code);
    if (executable.empty()) {
        result.executable_missing = code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND;
        result.error = WindowsFailure("Cannot locate executable " + args.front(), code);
        return result;
    }

    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;

    HANDLE stdout_read = nullptr;
    HANDLE stdout_write = nullptr;
    HANDLE stderr_read = nullptr;
    HANDLE stderr_write = nullptr;
    HANDLE stdin_read = nullptr;
    HANDLE stdin_write = nullptr;
    if (!CreatePipe(&stdout_read, &stdout_write, &security, 0) ||
        !CreatePipe(&stderr_read, &stderr_write, &security, 0) ||
        !CreatePipe(&stdin_read, &stdin_write, &security, 0) ||
        !SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(stderr_read, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(stdin_write, HANDLE_FLAG_INHERIT, 0)) {
        result.error = WindowsFailure("Cannot set up process pipes", GetLastError());
        CloseWindowsHandle(stdout_read);
        CloseWindowsHandle(stdout_write);
        CloseWindowsHandle(stderr_read);
        CloseWindowsHandle(stderr_write);
        CloseWindowsHandle(stdin_read);
        CloseWindowsHandle(stdin_write);
        return result;
    }

    // Concurrent children must never inherit another request's pipes.
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = stdin_read;
    startup.StartupInfo.hStdOutput = stdout_write;
    startup.StartupInfo.hStdError = stderr_write;
    HANDLE handles[] = {stdin_read, stdout_write, stderr_write};
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> attributes(bytes);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    const bool initialized = bytes &&
        InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes);
    PROCESS_INFORMATION process{};
    DWORD creation_flags = CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
    if (options.create_process_group) {
        creation_flags |= CREATE_NEW_PROCESS_GROUP;
    }
    const bool configured = initialized && UpdateProcThreadAttribute(
        startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handles, sizeof(handles), nullptr, nullptr);
    const bool created = configured && CreateProcessW(
        executable.c_str(), command_line.data(), nullptr, nullptr, TRUE,
        creation_flags, nullptr, nullptr, &startup.StartupInfo, &process);
    const DWORD creation_error = GetLastError();
    if (initialized) DeleteProcThreadAttributeList(startup.lpAttributeList);
    CloseHandle(stdin_read);
    CloseHandle(stdout_write);
    CloseHandle(stderr_write);
    if (!created) {
        CloseHandle(stdin_write);
        CloseHandle(stdout_read);
        CloseHandle(stderr_read);
        result.error = WindowsFailure(configured ? "Cannot start " + args.front()
                                                 : "Cannot configure process handles", creation_error);
        return result;
    }

    HANDLE job = nullptr;
    if (options.create_process_group) {
        job = CreateJobObjectA(nullptr, nullptr);
        if (job) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!SetInformationJobObject(
                    job,
                    JobObjectExtendedLimitInformation,
                    &limits,
                    sizeof(limits)) ||
                !AssignProcessToJobObject(job, process.hProcess)) {
                CloseHandle(job);
                job = nullptr;
            }
        }
    }
    if (control) {
        control->Attach(
            reinterpret_cast<std::intptr_t>(process.hProcess),
            reinterpret_cast<std::intptr_t>(job));
    }

    const auto write_input = [&](const std::string& input) {
        if (!stdin_write) {
            return;
        }
        if (input.empty()) {
            CloseHandle(stdin_write);
            stdin_write = nullptr;
            return;
        }
        size_t offset = 0;
        while (offset < input.size()) {
            DWORD written = 0;
            const DWORD count = static_cast<DWORD>(
                std::min<size_t>(input.size() - offset, 65536));
            if (!WriteFile(stdin_write, input.data() + offset, count, &written, nullptr) ||
                written == 0) {
                break;
            }
            offset += written;
        }
    };
    // Drain both output pipes while the child consumes large input.
    std::thread writer;
    if (exchange) {
        if (!stdin_text.empty()) write_input(stdin_text);
        on_stdout = [&](const std::string& chunk) { exchange(chunk, write_input); };
    } else if (!stdin_text.empty()) {
        writer = std::thread([&] {
            write_input(stdin_text);
            write_input({});
        });
    } else {
        write_input({});
    }

    DWORD wait_error = ERROR_SUCCESS;
    bool stop_started = false;
    auto stop_sent_at = std::chrono::steady_clock::time_point{};
    while (true) {
        const size_t output_size_before = result.output.size();
        const size_t error_size_before = result.error.size();
        DrainWindowsPipe(stdout_read, result.output, on_stdout);
        DrainWindowsPipe(stderr_read, result.error, {});
        const auto now = std::chrono::steady_clock::now();
        if (result.output.size() != output_size_before ||
            result.error.size() != error_size_before) {
            last_activity_at = now;
        }
        const bool absolute_timeout = options.timeout_seconds > 0 &&
            now - started_at >= std::chrono::seconds(options.timeout_seconds);
        const bool idle_timeout = options.idle_timeout_seconds > 0 &&
            now - last_activity_at >= std::chrono::seconds(options.idle_timeout_seconds);
        const bool timeout = absolute_timeout || idle_timeout;
        const bool cancelled =
            (cancel_requested && cancel_requested->load()) ||
            (control && control->StopRequested());
        if ((timeout || cancelled) && !stop_started) {
            stop_started = true;
            stop_sent_at = now;
            result.timed_out = timeout;
            timed_out_for_inactivity = idle_timeout && !absolute_timeout;
            result.cancelled = !timeout;
            if (control) {
                control->RequestStop();
            } else if (job) {
                TerminateJobObject(job, timeout ? 124 : 130);
            } else {
                TerminateProcess(process.hProcess, timeout ? 124 : 130);
            }
        } else if (stop_started &&
                   now - stop_sent_at >= std::chrono::milliseconds(options.terminate_grace_ms)) {
            if (control) {
                control->TerminateAttached(true);
            }
        }
        const DWORD wait = WaitForSingleObject(process.hProcess, 40);
        if (wait == WAIT_OBJECT_0) break;
        if (wait == WAIT_FAILED) {
            wait_error = GetLastError();
            TerminateProcess(process.hProcess, 1);
            break;
        }
    }
    DrainWindowsPipe(stdout_read, result.output, on_stdout);
    DrainWindowsPipe(stderr_read, result.error, {});
    if (writer.joinable()) writer.join();
    write_input({});
    DWORD exit_code = static_cast<DWORD>(-1);
    if (wait_error) {
        result.error = WindowsFailure("Cannot wait for process", wait_error);
    } else if (!GetExitCodeProcess(process.hProcess, &exit_code)) {
        result.error = WindowsFailure("Cannot read process exit code", GetLastError());
        exit_code = static_cast<DWORD>(-1);
    }
    if (control) {
        if (control->StopRequested() && !result.timed_out) {
            result.cancelled = true;
        }
        control->Detach();
    }
    result.exit_code = result.timed_out ? 124 : (result.cancelled ? 130 : static_cast<int>(exit_code));
    if (result.timed_out) {
        const int seconds = timed_out_for_inactivity
            ? options.idle_timeout_seconds
            : options.timeout_seconds;
        result.error = timed_out_for_inactivity
            ? "Operation timed out after " + std::to_string(seconds) +
                " seconds without output."
            : "Operation timed out after " + std::to_string(seconds) + " seconds.";
    } else if (result.cancelled && result.error.empty()) {
        result.error = "Operation stopped.";
    }
    CloseHandle(stdout_read);
    CloseHandle(stderr_read);
    if (job) {
        CloseHandle(job);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
#else
    int stdout_pipe[2] = {-1, -1};
    int stderr_pipe[2] = {-1, -1};
    int stdin_pipe[2] = {-1, -1};
    if (pipe(stdout_pipe) != 0 || pipe(stderr_pipe) != 0 || pipe(stdin_pipe) != 0) {
        CloseFd(stdout_pipe[0]);
        CloseFd(stdout_pipe[1]);
        CloseFd(stderr_pipe[0]);
        CloseFd(stderr_pipe[1]);
        CloseFd(stdin_pipe[0]);
        CloseFd(stdin_pipe[1]);
        result.error = "Cannot create process pipes.";
        return result;
    }

    const pid_t child = fork();
    if (child < 0) {
        CloseFd(stdout_pipe[0]);
        CloseFd(stdout_pipe[1]);
        CloseFd(stderr_pipe[0]);
        CloseFd(stderr_pipe[1]);
        CloseFd(stdin_pipe[0]);
        CloseFd(stdin_pipe[1]);
        result.error = "Cannot start command.";
        return result;
    }
    if (child == 0) {
        if (options.create_process_group) {
            setpgid(0, 0);
        }
        dup2(stdin_pipe[0], STDIN_FILENO);
        dup2(stdout_pipe[1], STDOUT_FILENO);
        dup2(stderr_pipe[1], STDERR_FILENO);
        close(stdin_pipe[0]);
        close(stdin_pipe[1]);
        close(stdout_pipe[0]);
        close(stdout_pipe[1]);
        close(stderr_pipe[0]);
        close(stderr_pipe[1]);

        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const std::string& arg : args) {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        const int failure = errno == ENOENT || errno == ENOTDIR ? 127 : 126;
        constexpr char message[] = "Cannot execute command.\n";
        size_t offset = 0;
        while (offset < sizeof(message) - 1) {
            const ssize_t count = write(
                STDERR_FILENO,
                message + offset,
                sizeof(message) - 1 - offset);
            if (count > 0) {
                offset += static_cast<size_t>(count);
                continue;
            }
            if (count < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        _exit(failure);
    }

    if (options.create_process_group) {
        setpgid(child, child);
    }
    if (control) {
        control->Attach(
            static_cast<std::intptr_t>(child),
            options.create_process_group ? static_cast<std::intptr_t>(child) : 0);
    }

    close(stdin_pipe[0]);
    close(stdout_pipe[1]);
    close(stderr_pipe[1]);
    IgnoreSigpipeForProcess();
    const auto write_input = [&](const std::string& input) {
        if (stdin_pipe[1] < 0) {
            return;
        }
        if (input.empty()) {
            close(stdin_pipe[1]);
            stdin_pipe[1] = -1;
            return;
        }
        size_t offset = 0;
        while (offset < input.size()) {
            const ssize_t count = write(
                stdin_pipe[1], input.data() + offset, input.size() - offset);
            if (count > 0) {
                offset += static_cast<size_t>(count);
            } else if (count >= 0 || errno != EINTR) {
                break;
            }
        }
    };
    if (!stdin_text.empty()) {
        write_input(stdin_text);
    }
    if (exchange) {
        on_stdout = [&](const std::string& chunk) { exchange(chunk, write_input); };
    } else {
        write_input({});
    }
    SetNonBlocking(stdout_pipe[0]);
    SetNonBlocking(stderr_pipe[0]);

    bool stdout_open = true;
    bool stderr_open = true;
    bool running = true;
    bool stop_started = false;
    int wait_status = 0;
    auto stop_sent_at = std::chrono::steady_clock::time_point{};
    auto terminate = [&](bool force) {
        if (control) {
            control->TerminateAttached(force);
            return;
        }
        const int signal = force ? SIGKILL : SIGTERM;
        if (options.create_process_group) {
            if (kill(-child, signal) == 0 || errno != ESRCH) {
                return;
            }
        }
        kill(child, signal);
    };

    while (running || stdout_open || stderr_open) {
        pollfd descriptors[2]{};
        nfds_t descriptor_count = 0;
        if (stdout_open) {
            descriptors[descriptor_count++] = {stdout_pipe[0], POLLIN | POLLHUP, 0};
        }
        if (stderr_open) {
            descriptors[descriptor_count++] = {stderr_pipe[0], POLLIN | POLLHUP, 0};
        }
        if (descriptor_count > 0) {
            poll(descriptors, descriptor_count, 40);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }

        const size_t output_size_before = result.output.size();
        const size_t error_size_before = result.error.size();
        stdout_open = stdout_open && DrainPosixFd(stdout_pipe[0], result.output, on_stdout);
        stderr_open = stderr_open && DrainPosixFd(stderr_pipe[0], result.error, {});

        const auto now = std::chrono::steady_clock::now();
        if (result.output.size() != output_size_before ||
            result.error.size() != error_size_before) {
            last_activity_at = now;
        }
        const bool absolute_timeout = options.timeout_seconds > 0 &&
            now - started_at >= std::chrono::seconds(options.timeout_seconds);
        const bool idle_timeout = options.idle_timeout_seconds > 0 &&
            now - last_activity_at >= std::chrono::seconds(options.idle_timeout_seconds);
        const bool timeout = absolute_timeout || idle_timeout;
        const bool cancelled =
            (cancel_requested && cancel_requested->load()) ||
            (control && control->StopRequested());
        if (running && (timeout || cancelled)) {
            if (!stop_started) {
                stop_started = true;
                stop_sent_at = now;
                result.timed_out = timeout;
                timed_out_for_inactivity = idle_timeout && !absolute_timeout;
                result.cancelled = !timeout;
                if (control && !control->StopRequested()) {
                    control->RequestStop();
                } else {
                    terminate(false);
                }
            } else if (now - stop_sent_at >=
                       std::chrono::milliseconds(options.terminate_grace_ms)) {
                terminate(true);
            }
        }

        if (running) {
            const pid_t waited = waitpid(child, &wait_status, WNOHANG);
            if (waited == child) {
                running = false;
            } else if (waited < 0 && errno != EINTR) {
                running = false;
            }
        }
    }
    write_input({});
    close(stdout_pipe[0]);
    close(stderr_pipe[0]);
    if (running) {
        waitpid(child, &wait_status, 0);
    }
    if (control) {
        if (control->StopRequested() && !result.timed_out) {
            result.cancelled = true;
        }
        control->Detach();
    }
    result.exit_code = result.timed_out ? 124 :
        (result.cancelled ? 130 : DecodeSystemExitCode(wait_status));
    result.executable_missing = result.exit_code == 127 && result.error == "Cannot execute command.\n";
    if (result.timed_out) {
        const int seconds = timed_out_for_inactivity
            ? options.idle_timeout_seconds
            : options.timeout_seconds;
        result.error = timed_out_for_inactivity
            ? "Operation timed out after " + std::to_string(seconds) +
                " seconds without output."
            : "Operation timed out after " + std::to_string(seconds) + " seconds.";
    } else if (result.cancelled && result.error.empty()) {
        result.error = "Operation stopped.";
    }
#endif
    return result;
}

std::string RemoteCommandRunner::ShellQuote(const std::string& value) {
    if (value.empty()) {
#ifdef _WIN32
        return "\"\"";
#else
        return "''";
#endif
    }
#ifdef _WIN32
    std::string quoted = "\"";
    for (char ch : value) {
        if (ch == '"') {
            quoted += "\"\"";
        } else {
            quoted += ch;
        }
    }
    quoted += "\"";
    return quoted;
#else
    std::string quoted = "'";
    for (char ch : value) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted += ch;
        }
    }
    quoted += "'";
    return quoted;
#endif
}

std::filesystem::path RemoteCommandRunner::MakeTempPath(const std::string& prefix) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    const auto thread_hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
    return std::filesystem::temp_directory_path() /
        (prefix + "-" + std::to_string(ticks) + "-" + std::to_string(thread_hash));
}

bool RemoteCommandRunner::WriteTextFile(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return false;
    }
    file << text;
    return static_cast<bool>(file);
}

std::string RemoteCommandRunner::ReadTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    std::ostringstream stream;
    stream << file.rdbuf();
    return stream.str();
}

} // namespace textlt
