#include "remote/remote_http_client.hpp"
#include "path_utils.hpp"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <chrono>

#include "remote/remote_command_runner.hpp"

namespace textlt {
namespace {

constexpr const char* kHttpStatusMarker = "TEXTLT_HTTP_STATUS:";
constexpr const char* kUserAgent = "textlt/1.0";
constexpr int kProgressWindowSeconds = 20;
constexpr int kConnectTimeoutSeconds = 20;
constexpr int kIdleSpeedLimitBytesPerSecond = 1;

std::filesystem::path MakeTempPath(const std::string& prefix) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    const auto thread_hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
    return std::filesystem::temp_directory_path() /
        (prefix + "-" + std::to_string(ticks) + "-" + std::to_string(thread_hash));
}

bool WriteBinaryFile(const std::filesystem::path& path, const std::string& content, std::string& error) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "Cannot write temporary HTTP body file: " + path.string();
        return false;
    }
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    if (!file) {
        error = "Cannot finish writing temporary HTTP body file: " + path.string();
        return false;
    }
    return true;
}

std::string CurlConfigQuote(const std::string& value) {
    std::string quoted = "\"";
    for (char ch : value) {
        switch (ch) {
            case '\\':
                quoted += "\\\\";
                break;
            case '"':
                quoted += "\\\"";
                break;
            case '\n':
                quoted += "\\n";
                break;
            case '\r':
                break;
            case '\t':
                quoted += "\\t";
                break;
            default:
                quoted += ch;
                break;
        }
    }
    quoted += "\"";
    return quoted;
}

bool ContainsControlNewline(const std::string& value) {
    return value.find('\n') != std::string::npos || value.find('\r') != std::string::npos;
}

std::string StripCurlProgressBars(const std::string& text) {
    std::string result;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        bool is_progress = true;
        for (char ch : line) {
            if (ch != '#' && ch != '=' && ch != ' ' && ch != '\r') {
                is_progress = false;
                break;
            }
        }
        if (!is_progress || line.empty()) {
            if (!result.empty()) {
                result += '\n';
            }
            result += line;
        }
    }
    return result;
}

bool ValidateCurlConfigValue(const std::string& label, const std::string& value, std::string& error) {
    if (ContainsControlNewline(value)) {
        error = label + " cannot contain newline characters.";
        return false;
    }
    return true;
}

std::string BuildCurlConfig(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::filesystem::path* output_path,
    const std::filesystem::path* upload_file_path,
    const std::filesystem::path* body_file_path,
    int timeout_seconds,
    bool streaming,
    bool follow_redirects,
    std::string& error) {
    if (!ValidateCurlConfigValue("HTTP method", method, error) ||
        !ValidateCurlConfigValue("HTTP URL", url, error)) {
        return {};
    }

    std::ostringstream config;
    config << "show-error\n";
    if (follow_redirects) {
        config << "location\n";
    }
    config << "no-buffer\n";
    if (streaming) {
        config << "silent\n";
    } else {
        config << "progress-bar\n";
    }
    config << "user-agent = " << CurlConfigQuote(kUserAgent) << "\n";
    config << "connect-timeout = " << kConnectTimeoutSeconds << "\n";
    if (!streaming) {
        config << "speed-time = " << kProgressWindowSeconds << "\n";
        config << "speed-limit = " << kIdleSpeedLimitBytesPerSecond << "\n";
        if (timeout_seconds > 0) {
            config << "max-time = " << timeout_seconds << "\n";
        }
    }
    config << "request = " << CurlConfigQuote(method.empty() ? "GET" : method) << "\n";
    config << "url = " << CurlConfigQuote(url) << "\n";

    for (const std::string& header : headers) {
        if (!ValidateCurlConfigValue("HTTP header", header, error)) {
            return {};
        }
        config << "header = " << CurlConfigQuote(header) << "\n";
    }

    if (body_file_path) {
        config << "data-binary = " << CurlConfigQuote("@" + Utf8FromPath(*body_file_path)) << "\n";
    } else if (upload_file_path) {
        config << "data-binary = " << CurlConfigQuote("@" + Utf8FromPath(*upload_file_path)) << "\n";
    }

    if (output_path) {
        config << "output = " << CurlConfigQuote(Utf8FromPath(*output_path)) << "\n";
    }

    config << "write-out = " << CurlConfigQuote(std::string("\\n") + kHttpStatusMarker + "%{http_code}\\n") << "\n";
    return config.str();
}

long ExtractHttpStatus(std::string& output) {
    const std::string marker = kHttpStatusMarker;
    const std::size_t marker_pos = output.rfind(marker);
    if (marker_pos == std::string::npos) {
        return 0;
    }

    const std::size_t status_start = marker_pos + marker.size();
    std::size_t status_end = status_start;
    while (status_end < output.size() && std::isdigit(static_cast<unsigned char>(output[status_end]))) {
        ++status_end;
    }

    long status = 0;
    try {
        status = std::stol(output.substr(status_start, status_end - status_start));
    } catch (...) {
        status = 0;
    }

    std::size_t remove_start = marker_pos;
    if (remove_start > 0 && output[remove_start - 1] == '\n') {
        --remove_start;
    }
    std::size_t remove_end = status_end;
    if (remove_end < output.size() && output[remove_end] == '\r') {
        // A text-mode Windows stdout translates both trailer newlines to CRLF.
        if (remove_start > 0 && output[remove_start - 1] == '\r') --remove_start;
        ++remove_end;
    }
    if (remove_end < output.size() && output[remove_end] == '\n') {
        ++remove_end;
    }
    output.erase(remove_start, remove_end - remove_start);
    return status;
}

} // namespace

RemoteHttpResponse RemoteHttpClient::Request(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::string& request_body,
    int timeout_seconds) const {
    const std::string* body = request_body.empty() ? nullptr : &request_body;
    return RunCurl(method, url, headers, nullptr, nullptr, body, timeout_seconds, nullptr, {}, nullptr);
}

RemoteHttpResponse RemoteHttpClient::RequestStreaming(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::string& request_body,
    int timeout_seconds,
    const std::atomic<bool>* cancel_requested,
    OutputCallback on_body_chunk,
    RemoteCommandControl* command_control,
    bool follow_redirects) const {
    const std::string* body = request_body.empty() ? nullptr : &request_body;
    return RunCurl(
        method, url, headers, nullptr, nullptr, body, timeout_seconds,
        cancel_requested, std::move(on_body_chunk), command_control, follow_redirects);
}

RemoteHttpResponse RemoteHttpClient::Download(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::filesystem::path& output_path,
    const std::string& request_body,
    int timeout_seconds) const {
    const std::string* body = request_body.empty() ? nullptr : &request_body;
    return RunCurl(method, url, headers, &output_path, nullptr, body, timeout_seconds, nullptr, {}, nullptr);
}

RemoteHttpResponse RemoteHttpClient::DownloadCancelable(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::filesystem::path& output_path,
    const std::string& request_body,
    int timeout_seconds,
    const std::atomic<bool>* cancel_requested,
    RemoteCommandControl* command_control) const {
    const std::string* body = request_body.empty() ? nullptr : &request_body;
    return RunCurl(
        method, url, headers, &output_path, nullptr, body, timeout_seconds,
        cancel_requested, {}, command_control);
}

RemoteHttpResponse RemoteHttpClient::UploadFile(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::filesystem::path& input_path,
    int timeout_seconds) const {
    return RunCurl(method, url, headers, nullptr, &input_path, nullptr, timeout_seconds, nullptr, {}, nullptr);
}

RemoteHttpResponse RemoteHttpClient::RunCurl(
    const std::string& method,
    const std::string& url,
    const std::vector<std::string>& headers,
    const std::filesystem::path* output_path,
    const std::filesystem::path* upload_file_path,
    const std::string* request_body,
    int timeout_seconds,
    const std::atomic<bool>* cancel_requested,
    OutputCallback on_body_chunk,
    RemoteCommandControl* command_control,
    bool follow_redirects) const {
    RemoteHttpResponse response;
    std::error_code fs_error;
    if (output_path) {
        const std::filesystem::path parent = output_path->parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, fs_error);
            if (fs_error) {
                response.error = "Cannot create local directory: " + parent.string() + "\n" + fs_error.message();
                return response;
            }
        }
    }
    if (upload_file_path && !std::filesystem::exists(*upload_file_path, fs_error)) {
        response.error = "Cannot read upload file: " + Utf8FromPath(*upload_file_path);
        return response;
    }

    std::filesystem::path body_path;
    std::filesystem::path body_directory;
    const std::filesystem::path* body_path_ptr = nullptr;
    if (request_body) {
        body_directory = MakeTempPath("textlt-remote-http-body");
        if (!std::filesystem::create_directory(body_directory, fs_error)) {
            response.error = "Cannot create temporary HTTP body directory.";
            return response;
        }
#ifndef _WIN32
        std::filesystem::permissions(body_directory, std::filesystem::perms::owner_all, fs_error);
        if (fs_error) {
            std::filesystem::remove(body_directory, fs_error);
            response.error = "Cannot protect temporary HTTP body directory.";
            return response;
        }
#endif
        body_path = body_directory / "body";
        if (!WriteBinaryFile(body_path, *request_body, response.error)) {
            std::filesystem::remove(body_path, fs_error);
            std::filesystem::remove(body_directory, fs_error);
            return response;
        }
        body_path_ptr = &body_path;
    }

    std::string config_error;
    const std::string config = BuildCurlConfig(
        method,
        url,
        headers,
        output_path,
        upload_file_path,
        body_path_ptr,
        timeout_seconds,
        static_cast<bool>(on_body_chunk),
        follow_redirects,
        config_error);
    if (!config_error.empty()) {
        response.error = config_error;
        if (!body_path.empty()) {
            std::filesystem::remove(body_path, fs_error);
            std::filesystem::remove(body_directory, fs_error);
        }
        return response;
    }

    const bool streaming = static_cast<bool>(on_body_chunk);
    RemoteCommandRunner runner;
    RemoteCommandResult command_result = runner.RunStreaming(
        {"curl", "--disable", "--config", "-"}, config, cancel_requested, std::move(on_body_chunk),
        streaming ? RemoteCommandOptions{0, 300, true, timeout_seconds}
                  : RemoteCommandOptions{timeout_seconds, 300, true, 0},
        command_control);
    response.body = command_result.output;
    response.status_code = ExtractHttpStatus(response.body);

    if (!body_path.empty()) {
        std::filesystem::remove(body_path, fs_error);
        std::filesystem::remove(body_directory, fs_error);
    }

    response.ok = command_result.exit_code == 0 && response.status_code >= 200 && response.status_code < 300;
    if (!response.ok) {
        if (command_result.exit_code != 0) {
            response.error = CurlError(command_result);
        } else if (response.status_code == 0) {
            response.error = "curl returned no HTTP status.";
        } else {
            response.http_error = true;
            response.error = "HTTP " + std::to_string(response.status_code);
        }
        if (output_path && command_result.exit_code >= 0 && !command_result.executable_missing &&
            command_result.exit_code != 126) {
            std::filesystem::remove(*output_path, fs_error);
        }
    }

    return response;
}

std::string RemoteHttpClient::UrlEncode(const std::string& value) {
    std::ostringstream encoded;
    encoded << std::uppercase << std::hex << std::setfill('0');
    for (unsigned char ch : value) {
        if ((ch >= 'A' && ch <= 'Z') ||
            (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            encoded << static_cast<char>(ch);
        } else {
            encoded << '%' << std::setw(2) << static_cast<int>(ch);
        }
    }
    return encoded.str();
}

std::string RemoteHttpClient::CurlError(const RemoteCommandResult& result) {
    if (result.exit_code == 0) return {};
    const std::string detail = StripCurlProgressBars(result.error);
    if (result.executable_missing) {
#ifdef _WIN32
        return detail + "\nAdd curl.exe to PATH or run textlt-install-runtime-deps.ps1 in PowerShell.";
#elif defined(__APPLE__)
        return "Cannot find curl. Check /usr/bin/curl or install curl with Homebrew (brew install curl).";
#elif defined(__linux__)
        return "Cannot find curl. Run textlt-install-runtime-deps.sh or, on Debian/Ubuntu, sudo apt install curl.";
#else
        return "Cannot find curl. Install curl and add it to PATH.";
#endif
    }
    if (result.cancelled || result.timed_out || result.exit_code == -1) return detail;
    std::string category = "curl failed";
    switch (result.exit_code) {
        case 5: case 6: case 7: case 18: case 28: case 35: case 52:
        case 55: case 56: case 60: case 92:
            category = "Network or TLS error";
            break;
    }
    return category + " (curl exit " + std::to_string(result.exit_code) + ")" +
        (detail.empty() ? "." : ": " + detail);
}

bool RemoteHttpClient::CheckCurlExecutable(std::string& error) {
    const auto result = RemoteCommandRunner{}.RunStreaming(
        {"curl", "--disable", "--version"}, {}, nullptr, {}, {5});
    error = CurlError(result);
    return result.exit_code == 0;
}

} // namespace textlt
