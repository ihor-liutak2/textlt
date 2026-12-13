#include "remote/remote_http_client.hpp"

#include <cassert>
#include <iostream>
#include <string>

#include "remote/remote_command_runner.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
namespace fs = std::filesystem;

int FakeCurl(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--disable" &&
        std::string(argv[2]) == "--version") {
        std::cout << "fixture curl";
        return 0;
    }
    if (argc == 4 && std::string(argv[1]) == "--disable" &&
        std::string(argv[2]) == "--config" && std::string(argv[3]) == "-") {
        const std::string config(std::istreambuf_iterator<char>(std::cin), {});
        if (config.find("https://fixture/network") != std::string::npos) {
            std::cerr << "could not resolve host";
            return 6;
        }
        if (config.find("https://fixture/http") != std::string::npos) {
            std::cout << R"({"ok":false})" << "\nTEXTLT_HTTP_STATUS:401\n";
            return 0;
        }
    }
    if (argc == 5 && std::string(argv[1]).empty() && std::string(argv[2]) == "a b\\" &&
        std::string(argv[3]) == "x\\\"y" && std::string(argv[4]) == "&%PATH%|>") {
        std::cout << std::string(65536, 'o') << std::flush;
        std::cerr << "diagnostic";
        const std::string input(std::istreambuf_iterator<char>(std::cin), {});
        return input == std::string(65536, 'i') ? 37 : 38;
    }
    return 99;
}

bool TestExecution(const fs::path& self) {
    using namespace textlt;
    const auto directory = fs::temp_directory_path() /
        ("textlt curl " + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(directory)) return false;
#ifdef _WIN32
    const auto program = directory / "curl.exe";
    const auto* original = _wgetenv(L"PATH");
    const auto search = directory.wstring() + L";" + (original ? original : L"");
    wchar_t system[MAX_PATH];
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (length && length < MAX_PATH && fs::exists(fs::path(system) / "curl.exe")) {
        if (!SetEnvironmentVariableW(L"PATH", nullptr)) return false;
        const auto version = RemoteCommandRunner{}.Run({"curl", "--version"});
        if (version.exit_code != 0 || version.output.find("curl ") != 0) return false;
    }
    if (!SetEnvironmentVariableW(L"PATH", search.c_str())) return false;
#else
    const auto program = directory / "curl";
    if (setenv("PATH", directory.c_str(), 1)) return false;
#endif
    fs::copy_file(self, program);
    std::string error;
    RemoteHttpClient client;
    const auto probe = RemoteCommandRunner{}.RunStreaming({"curl", "--disable", "--version"}, {}, nullptr, {}, {5});
    if (probe.output != "fixture curl") return false;
    bool ok = client.CheckCurlExecutable(error) && error.empty();
    const auto network = client.Request("GET", "https://fixture/network", {});
    const auto http = client.RequestStreaming("GET", "https://fixture/http", {}, {}, 5, nullptr, {});
    ok = ok && !network.ok && !network.http_error &&
        network.error.find("curl exit 6") != std::string::npos &&
        network.error.find("could not resolve host") != std::string::npos &&
        !http.ok && http.http_error && http.status_code == 401 && http.error == "HTTP 401" &&
        http.body == R"({"ok":false})";
#ifdef _WIN32
    RemoteCommandRunner runner;
    const auto quoted = runner.Run({program.u8string(), "", "a b\\", "x\\\"y", "&%PATH%|>"},
                                   std::string(65536, 'i'));
    ok = ok && quoted.exit_code == 37 && quoted.output == std::string(65536, 'o') &&
        quoted.error == "diagnostic";
    const auto invalid = directory / "invalid.exe";
    std::ofstream(invalid) << "invalid image";
    const auto failed = runner.Run({invalid.u8string()});
    const auto missing = runner.Run({(directory / "missing.exe").u8string()});
    ok = ok && failed.exit_code == -1 && !failed.executable_missing &&
        failed.error.find("Cannot start") != std::string::npos &&
        failed.error.find("Windows error") != std::string::npos &&
        missing.executable_missing && client.CurlError(missing).find(".ps1") != std::string::npos &&
        client.CurlError(missing).find("apt") == std::string::npos;
#endif
    fs::remove_all(directory);
    return ok;
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 1) return FakeCurl(argc, argv);
    if (!TestExecution(argv[0])) {
        std::cerr << "External curl regression test failed\n";
        return 1;
    }
    using textlt::RemoteHttpClient;

    std::cerr << "Unreserved URL characters\n";
    assert(RemoteHttpClient::UrlEncode("abcXYZ012-_.~") == "abcXYZ012-_.~");
    assert(RemoteHttpClient::UrlEncode("a b") == "a%20b");
    std::cerr << "Reserved URL characters\n";
    assert(RemoteHttpClient::UrlEncode("x/y?q=1&n=2") == "x%2Fy%3Fq%3D1%26n%3D2");
    std::cerr << "UTF-8 URL encoding\n";
    assert(RemoteHttpClient::UrlEncode("привіт").find('%') != std::string::npos);

    std::cout << "remote_http_client_test passed\n";
    return 0;
}
