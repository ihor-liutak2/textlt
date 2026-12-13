#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace textlt::connect_ui {

struct TextLTCheckInput {
    std::string port, active_port, address;
    bool paired = false;
    bool discovery = false;
    bool verified = false;
    bool reconnecting = false;
    std::vector<std::string> details;
};

struct TextLTCommand {
    std::string label, instructions, command;
};

struct TextLTReport {
    std::string environment, next, listener, discovery, firewall, hint;
    std::vector<std::string> details;
    std::vector<TextLTCommand> commands;
    std::string Summary() const;
};

// A single read-only check. Only the owner thread consumes the result.
class TextLTCheck {
public:
    TextLTCheck(TextLTCheckInput input, std::function<void()> redraw);
    ~TextLTCheck();
    std::optional<TextLTReport> Take();
private:
    std::atomic<bool> cancelled_{false}, ready_{false};
    TextLTReport result_;
    std::thread worker_;
};

} // namespace textlt::connect_ui
