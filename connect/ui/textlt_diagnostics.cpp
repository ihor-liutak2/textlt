#include "textlt_diagnostics.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <sstream>

#include "network_diagnostics.hpp"
#include "remote/remote_command_runner.hpp"
#include "textlt/connect/network.hpp"

namespace textlt::connect_ui {
namespace {

using Commands = std::vector<TextLTCommand>;

std::string Port(const std::string& value) {
    unsigned port = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !port || port > 65535) return {};
    return std::to_string(port);
}

RemoteCommandResult Read(std::vector<std::string> args, const std::atomic<bool>& cancelled) {
    if (cancelled) return {};
    return RemoteCommandRunner().RunStreaming(args, {}, &cancelled, {}, {4});
}

#if defined(__linux__)
std::string PrivateSubnet(const NetworkEnvironment& network, const std::string& address) {
    for (const auto& item : network.addresses) {
        if (!item.ipv4 || item.address != address || !item.usable || item.prefix < 16 || item.prefix > 30) continue;
        if (connect::NormalizeAddress(address) != address) continue;
        std::istringstream input(address);
        unsigned a, b, c, d;
        char dot;
        if (!(input >> a >> dot >> b >> dot >> c >> dot >> d)) continue;
        if (!(a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168))) continue;
        const auto mask = 0xffffffffu << (32 - item.prefix);
        const auto base = ((a << 24) | (b << 16) | (c << 8) | d) & mask;
        return std::to_string(a) + "." + std::to_string(b) + "." + std::to_string((base >> 8) & 255) +
               "." + std::to_string(base & 255) + "/" + std::to_string(item.prefix);
    }
    return {};
}

void LinuxChecks(TextLTReport& report, const NetworkDiagnostics& network, const std::string& address,
                 const std::string& port, const std::atomic<bool>& cancelled) {
    auto& tools = report.commands;
    const std::string filter = port.empty() ? "47653" : "47653|" + port;
    tools.push_back({"Check ports", "Run in the Linux terminal. A row means a local socket is open.",
        "if sockets=$(ss -lntu); then printf '%s\\n' \"$sockets\" | grep -E ':(" + filter + ")[[:space:]]' || echo 'No matching socket found'; fi"});
    if (network.container) {
        report.hint = "Check the host network and published ports. Nearby search may stay inside the container. Try sharing details instead.";
    } else if (network.wsl) {
        const auto mode = Read({"wslinfo", "--networking-mode"}, cancelled);
        std::string name;
        std::istringstream(mode.output) >> name;
        if (name != "nat" && name != "mirrored" && name != "virtioproxy" && name != "none") name = "unknown mode";
        report.environment = "WSL on Windows · " + name;
        report.hint = name == "mirrored"
            ? "Check Windows and Hyper-V firewall rules as well as Linux rules."
            : "In WSL Settings, try mirrored networking if available. Then restart WSL.";
        tools.push_back({"Check WSL", "Run in Windows PowerShell to see which WSL version is installed.", "wsl.exe --version"});
        if (!port.empty() && !address.empty() && connect::NormalizeAddress(address) == address &&
            address.find_first_not_of("0123456789.") == std::string::npos) {
            tools.push_back({"Test from Windows", "With receiving on, run in Windows PowerShell. This tests Windows to WSL only.",
                "Test-NetConnection -ComputerName " + address + " -Port " + port});
        }
        tools.push_back({"Check Windows rules", "Run in Windows PowerShell as administrator. Look for the WSL inbound policy.",
            "Get-NetFirewallHyperVVMSetting -PolicyStore ActiveStore -Name '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' | Format-List Enabled,DefaultInboundAction"});
    } else {
        auto vm = Read({"systemd-detect-virt", "--vm"}, cancelled);
        if (vm.exit_code == 0) {
            report.environment = "Linux virtual machine";
            report.hint = "Check the VM network adapter. Bridged mode can put both devices on the same trusted network.";
        } else if (vm.exit_code != 1) report.environment = "Linux · host or VM unknown";
        else report.environment = "Linux · no VM detected";
    }

    bool readable = false, blocked = false, policy = false;
    for (const auto* tool : {"iptables", "ip6tables"}) {
        auto result = Read({tool, "-S", "INPUT"}, cancelled);
        if (result.exit_code != 0) continue;
        readable = true;
        std::istringstream rules(result.output);
        for (std::string line; std::getline(rules, line);) {
            if (line == "-P INPUT DROP") policy = true;
            if (line.find("-j DROP") == std::string::npos && line.find("-j REJECT") == std::string::npos) continue;
            const auto padded = line + " ";
            if ((!port.empty() && padded.find("-p tcp ") != std::string::npos &&
                 padded.find("--dport " + port + " ") != std::string::npos) ||
                (padded.find("-p udp ") != std::string::npos && padded.find("--dport 47653 ") != std::string::npos))
                blocked = true;
        }
    }
    if (blocked) report.firewall = "A blocking rule mentions a TextLT port. Check its source and order before changing it.";
    else if (policy) report.firewall = "Incoming traffic is restricted by default. Check exceptions for TextLT.";
    else if (readable) report.firewall = "No direct block found in the rules we could read. Other filters may apply.";
    std::error_code ec;
    if (std::filesystem::exists("/usr/sbin/ufw", ec)) {
        tools.push_back({"Check firewall", "Run in Linux Terminal. If UFW is inactive, skip UFW changes.", "sudo ufw status verbose"});
        const auto subnet = PrivateSubnet(network.local, address);
        if (!subnet.empty() && !network.wsl && !network.container && !port.empty()) {
            const auto tcp = " proto tcp from " + subnet + " to any port " + port;
            const auto udp = " proto udp from " + subnet + " to any port 47653";
            tools.push_back({"Allow on home network", "Only with active UFW on trusted Wi-Fi. Allows this IPv4 subnet to discover and send to this device. Pairing uses an extra temporary port.",
                "sudo ufw allow" + tcp + " && sudo ufw allow" + udp});
            tools.push_back({"Undo UFW changes", "Only remove rules you added above. Keep pre-existing rules.",
                "sudo ufw delete allow" + tcp + " && sudo ufw delete allow" + udp});
        }
    } else if (std::filesystem::exists("/usr/sbin/firewall-cmd", ec) || std::filesystem::exists("/usr/bin/firewall-cmd", ec)) {
        tools.push_back({"Check firewall", "Run in Linux Terminal. Look for allowed ports in the active network zone.",
            "firewall-cmd --get-active-zones && firewall-cmd --list-all"});
    } else {
        tools.push_back({"Check firewall", "Run in Linux Terminal. Look for drop or reject rules. Do not share the full output.",
            "if command -v nft >/dev/null; then sudo nft list ruleset; else sudo iptables -S INPUT; sudo ip6tables -S INPUT; fi"});
    }
}
#elif defined(_WIN32)
void WindowsChecks(TextLTReport& report, const std::string& port, const std::atomic<bool>& cancelled) {
    const auto numbers = port.empty() ? "47653" : "47653," + port;
    const std::string inspect =
        "Get-NetFirewallRule -PolicyStore ActiveStore -Enabled True -Direction Inbound -Action Block | "
        "Get-NetFirewallPortFilter | Where-Object { $_.LocalPort -in @(" + numbers + ") }";
    const auto result = Read({"powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
        "$ErrorActionPreference='Stop'; $pc=Get-CimInstance Win32_ComputerSystem; "
        "if ($pc.Model -match 'Virtual Machine|VirtualBox|VMware|KVM|QEMU|Parallels') { 'VM' } else { 'HOST' }; "
        "if (@(" + inspect + ").Count) { 'BLOCK' } else { 'CHECKED' }"}, cancelled);
    if (result.output.find("VM") != std::string::npos) {
        report.environment = "Windows virtual machine";
        report.hint = "Check the VM adapter and host firewall. Try bridged networking on a trusted network.";
    } else report.environment = result.output.find("HOST") != std::string::npos
        ? "Windows · no VM detected" : "Windows · host or VM unknown";
    if (result.exit_code == 0 && result.output.find("BLOCK") != std::string::npos)
        report.firewall = "An inbound block mentions a TextLT port. Check the network profile and app it applies to.";
    else if (result.exit_code == 0 && result.output.find("CHECKED") != std::string::npos)
        report.firewall = "No explicit block found for these ports. Default policy may still apply.";
    report.commands.push_back({"Check firewall", "Run in Windows PowerShell to inspect inbound policy and port blocks.",
        "Get-NetFirewallProfile | Format-Table Name,Enabled,DefaultInboundAction; " + inspect});
    if (port.empty()) return;
    const auto name = "TextLT-LAN-" + port;
    const auto rule = " -Direction Inbound -Action Allow -Profile Private -RemoteAddress LocalSubnet -Program $app";
    report.commands.push_back({"Allow on private network", "Administrator PowerShell on a trusted private network only. Keep one TextLT instance open. Allows this app to receive on the two listed ports.",
        "$app = @(Get-Process -Name textlt -ErrorAction Stop).Path; if (@($app).Count -ne 1 -or !$app) { throw 'Open one TextLT instance' }; "
        "New-NetFirewallRule -Name " + name + "-TCP -DisplayName 'TextLT transfers' -Protocol TCP -LocalPort " + port + rule +
        "; New-NetFirewallRule -Name " + name + "-UDP -DisplayName 'TextLT discovery' -Protocol UDP -LocalPort 47653" + rule});
    report.commands.push_back({"Undo changes", "In administrator PowerShell, remove only the two rules created above.",
        "Remove-NetFirewallRule -Name " + name + "-TCP," + name + "-UDP"});
}
#elif defined(__APPLE__)
void MacChecks(TextLTReport& report, const std::atomic<bool>& cancelled) {
    const auto vm = Read({"/usr/sbin/sysctl", "-n", "kern.hv_vmm_present"}, cancelled);
    report.environment = vm.exit_code != 0 ? "macOS · host or VM unknown" :
        vm.output.find('1') != std::string::npos ? "macOS virtual machine" : "macOS · no VM detected";
    const auto state = Read({"/usr/libexec/ApplicationFirewall/socketfilterfw", "--getglobalstate"}, cancelled);
    if (state.exit_code == 0) report.firewall = state.output.find("disabled") != std::string::npos ?
        "The macOS app firewall is off. Other network filters may apply." : "Check permission for TextLT in Firewall Options.";
    report.hint = "In System Settings, search for Firewall. Open Options and allow incoming connections for TextLT.";
    report.commands.push_back({"Check firewall", "Run in Terminal to read the macOS app firewall status.",
        "/usr/libexec/ApplicationFirewall/socketfilterfw --getglobalstate"});
}
#endif

TextLTReport Inspect(const TextLTCheckInput& input, const std::atomic<bool>& cancelled) {
    TextLTReport report;
    report.details = input.details;
    const auto network = InspectLocalNetwork();
    report.environment = network.local.name;
    const auto port = Port(input.active_port.empty() ? input.port : input.active_port);
    const auto addresses = connect::ActiveNetworkAddresses();
    const bool available = std::any_of(addresses.begin(), addresses.end(), [&](const auto& a) {
        return a.ip == input.address;
    });
    if (input.reconnecting) report.next = "Reconnecting. Wait a few seconds, then check again.";
    else if (addresses.empty()) report.next = "Connect both devices to the same network.";
    else if (!available) report.next = "In Network, choose Use automatic settings. The selected address is unavailable.";
    else if (port.empty()) report.next = "Open Network and restore automatic settings to receive messages.";
    else if (!input.paired) report.next = "Open Devices and choose Pair nearby on both screens.";
    else if (input.active_port.empty()) report.next = "Open Devices, select a saved device and choose Connect.";
    else if (input.verified) report.next = "Device verified. Send a short message to check delivery.";
    else report.next = "Open TextLT on the other device and choose Connect. Check both devices use the same network.";
    report.listener = port.empty() ? "Receiving is off or the port is invalid." :
        (input.active_port.empty() ? "Receiving is off. Configured TCP port " : "Listening on TCP port ") + port + ".";
    if (!input.active_port.empty() && input.port != input.active_port)
        report.listener += " Reconnect to apply your new port.";
    report.discovery = input.discovery ? "Nearby search enabled · UDP 47653" : "Search off · Pair nearby starts UDP 47653.";
    report.firewall = "Rules unavailable. Use Commands to check.";
#if defined(__linux__)
    LinuxChecks(report, network, input.address, port, cancelled);
#elif defined(_WIN32)
    WindowsChecks(report, port, cancelled);
#elif defined(__APPLE__)
    MacChecks(report, cancelled);
#endif
    return report;
}
} // namespace

std::string TextLTReport::Summary() const {
    std::string text = "TextLT connection check\n" + environment + "\n" + next + "\n" + listener +
        "\n" + discovery + "\nFirewall · " + firewall + "\n" + hint;
    for (const auto& line : details) text += "\n" + line;
    return text;
}

TextLTCheck::TextLTCheck(TextLTCheckInput input, std::function<void()> redraw)
    : worker_([this, input = std::move(input), redraw = std::move(redraw)] {
        try {
            result_ = Inspect(input, cancelled_);
        } catch (const std::exception&) {
            result_.next = "Could not finish the network check. Try again.";
        }
        if (cancelled_) return;
        ready_ = true;
        redraw();
    }) {}

TextLTCheck::~TextLTCheck() {
    cancelled_ = true;
    if (worker_.joinable()) worker_.join();
}

std::optional<TextLTReport> TextLTCheck::Take() {
    if (!ready_.exchange(false)) return {};
    return std::move(result_);
}
} // namespace textlt::connect_ui
