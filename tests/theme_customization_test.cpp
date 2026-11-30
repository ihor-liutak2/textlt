#include <iostream>
#include <stdexcept>
#include <string>

#include "ftxui/screen/terminal.hpp"
#include "theme.hpp"

namespace {

void Require(bool condition, const std::string& description) {
    if (!condition) throw std::runtime_error(description);
}

void ExpectColor(const std::string& field, ftxui::Color actual, ftxui::Color expected) {
    const auto label = field + ": expected " + textlt::ThemeColorToString(expected) +
        ", got " + textlt::ThemeColorToString(actual);
    std::cerr << "[theme customization] " << label << '\n';
    Require(actual == expected, label);
}

void Run() {
    std::cerr << "[theme customization] Setting terminal color support to TrueColor\n";
    ftxui::Terminal::SetColorSupport(ftxui::Terminal::Color::TrueColor);

    ftxui::Color parsed;
    Require(textlt::ParseThemeColor("#123ABC", parsed), "Could not parse #123ABC");
    ExpectColor("Parsed hex", parsed, ftxui::Color::RGB(0x12, 0x3A, 0xBC));
    const auto serialized = textlt::ThemeColorToString(parsed);
    Require(serialized == "#123ABC", "Hex round-trip returned " + serialized);
    Require(textlt::ParseThemeColor(" cyan ", parsed), "Could not parse named color with spaces");
    ExpectColor("Parsed named color", parsed, ftxui::Color::Cyan);
    std::cerr << "[theme customization] Checking rejection of malformed hex\n";
    Require(!textlt::ParseThemeColor("#12ZZ00", parsed), "Accepted malformed hex color");

    std::cerr << "[theme customization] Applying background, syntax and button overrides\n";
    textlt::Theme theme;
    std::string error;
    const bool applied = textlt::ApplyThemeColorOverrides(
        theme,
        {{"background", "#010203"},
         {"syntax_keyword", "yellow"},
         {"button_primary", "#AABBCC"}},
        &error);
    Require(applied, "Could not apply valid overrides: " + error);
    Require(error.empty(), "Unexpected error applying valid overrides: " + error);
    ExpectColor("background", theme.background, ftxui::Color::RGB(1, 2, 3));
    ExpectColor("syntax_keyword", theme.syntax_keyword, ftxui::Color::Yellow);
    ExpectColor("button_primary", theme.button_primary, ftxui::Color::RGB(0xAA, 0xBB, 0xCC));

    const bool accepted_invalid = textlt::ApplyThemeColorOverrides(
        theme, {{"foreground", "invalid"}}, &error);
    std::cerr << "[theme customization] Invalid override diagnostic: " << error << '\n';
    Require(!accepted_invalid, "Accepted an invalid foreground override");
    Require(!error.empty(), "No diagnostic for an invalid foreground override");
}

} // namespace

int main() {
    try {
        Run();
        std::cerr << "[theme customization] All checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << "[theme customization] Failed: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
