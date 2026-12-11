#include "actions/action_model.hpp"

#include <array>
#include <algorithm>
#include <iomanip>
#include <random>
#include <sstream>
#include <unordered_set>

#include "ftxui/screen/string.hpp"

namespace textlt::actions {

bool ValidActionVariableName(std::string_view name) {
    if (name.empty() || name.front() == ' ' || name.back() == ' ') return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return c >= 128 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-' || c == '.';
    });
}

const ActionVariableOption* FindActionOption(const ActionVariables& variables, std::string_view id) {
    const auto found = std::find_if(variables.options.begin(), variables.options.end(),
        [&](const ActionVariableOption& option) { return option.id == id; });
    return found == variables.options.end() ? nullptr : &*found;
}

bool ValidateActionVariables(const ActionVariables& variables, std::string& error) {
    if (variables.options.size() >= kMaxActionVariableOptions) {
        error = "A page can have up to six options including Default.";
        return false;
    }
    if (variables.active_option != kDefaultActionOption &&
        !FindActionOption(variables, variables.active_option)) {
        error = "The active variable option does not exist.";
        return false;
    }
    std::unordered_set<std::string_view> ids;
    std::unordered_set<std::string_view> names;
    for (const auto& variable : variables.definitions) {
        if (variable.id.empty() || !ids.insert(variable.id).second ||
            !ValidActionVariableName(variable.name) || !names.insert(variable.name).second) {
            error = "Variable names must be valid and unique: " + variable.name;
            return false;
        }
        if (variable.input.find('\0') != std::string::npos) {
            error = "Variable input contains a null character.";
            return false;
        }
    }
    std::unordered_set<std::string_view> option_ids{kDefaultActionOption};
    std::unordered_set<std::string_view> option_names{"Default"};
    for (const auto& option : variables.options) {
        const int width = ftxui::string_width(option.name);
        if (width < 1 || width > kActionOptionWidth || option.name.front() == ' ' ||
            option.name.back() == ' ' || std::any_of(option.name.begin(), option.name.end(),
                [](unsigned char c) { return c < 32 || c == 127; })) {
            error = "An option name must fit in 1 to 12 terminal columns.";
            return false;
        }
        if (option.id.empty() || !option_ids.insert(option.id).second ||
            !option_names.insert(option.name).second) {
            error = "Option names must be unique: " + option.name;
            return false;
        }
        for (const auto& [id, input] : option.overrides) {
            if (!ids.count(id) || input.find('\0') != std::string::npos) {
                error = "Invalid variable override in " + option.name + ".";
                return false;
            }
        }
    }
    return true;
}

std::string LimitUtf8Characters(
    const std::string& value, std::size_t max_characters) {
    std::size_t offset = 0;
    std::size_t characters = 0;
    while (offset < value.size() && characters < max_characters) {
        const unsigned char first = static_cast<unsigned char>(value[offset]);
        std::size_t length = 1;
        if ((first & 0xE0) == 0xC0) length = 2;
        else if ((first & 0xF0) == 0xE0) length = 3;
        else if ((first & 0xF8) == 0xF0) length = 4;

        if (offset + length > value.size()) {
            length = 1;
        } else {
            for (std::size_t index = 1; index < length; ++index) {
                if ((static_cast<unsigned char>(value[offset + index]) & 0xC0) != 0x80) {
                    length = 1;
                    break;
                }
            }
        }
        offset += length;
        ++characters;
    }
    return offset == value.size() ? value : value.substr(0, offset);
}

std::string GenerateActionId() {
    static thread_local std::mt19937_64 generator(std::random_device{}());
    std::uniform_int_distribution<unsigned int> distribution(0, 255);
    std::array<unsigned char, 16> bytes{};
    for (auto& byte : bytes) byte = static_cast<unsigned char>(distribution(generator));
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0f) | 0x40);
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3f) | 0x80);
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (size_t index = 0; index < bytes.size(); ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10) output << '-';
        output << std::setw(2) << static_cast<int>(bytes[index]);
    }
    return output.str();
}

} // namespace textlt::actions
