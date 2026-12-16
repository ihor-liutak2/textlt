#include "actions/action_variable_resolver.hpp"

#include <cmath>
#include <ctime>
#include <locale>
#include <memory>
#include <sstream>
#include <vector>

#include <c_api/formulon_c.h>

namespace textlt::actions {
namespace {

// Formulas leave quoted Excel literals and sheet names intact. Templates
// support @@ as a literal at-sign and never re-scan inserted values.
template <typename Replace>
std::string TransformReferences(std::string_view input, bool formula, bool unescape, Replace replace) {
    std::string result;
    for (size_t i = 0; i < input.size();) {
        const char c = input[i];
        if (formula && (c == '"' || c == '\'')) {
            const size_t start = i++;
            while (i < input.size()) {
                if (input[i++] != c) continue;
                if (i == input.size() || input[i] != c) break;
                ++i;
            }
            result += input.substr(start, i - start);
        } else if (c == '@' && i + 1 < input.size() && input[i + 1] == '@') {
            result += unescape ? "@" : "@@";
            i += 2;
        } else if (c == '@') {
            const size_t end = input.find('@', i + 1);
            const auto name = end == input.npos ? std::string_view{} : input.substr(i + 1, end - i - 1);
            if (ValidActionVariableName(name)) {
                result += replace(name);
                i = end + 1;
            } else {
                result += input[i++];
            }
        } else {
            result += input[i++];
        }
    }
    return result;
}

std::string Reference(std::string_view name) {
    return "@" + std::string(name) + "@";
}

bool SetLiteral(fm_workbook_t* workbook, uint32_t row, const std::string& input,
    std::string& output) {
    const bool quoted = !input.empty() && input.front() == '\'';
    output = quoted ? input.substr(1) : input;
    if (!quoted && (input == "TRUE" || input == "FALSE")) {
        return fm_sheet_set_bool(workbook, 0, row, 0, input == "TRUE") == FM_STATUS_OK;
    }
    const size_t start = !input.empty() && (input.front() == '-' || input.front() == '+') ? 1 : 0;
    if (input.size() > start && input[start] >= '0' && input[start] <= '9' &&
        !(input.size() > start + 1 && input[start] == '0' &&
          input[start + 1] >= '0' && input[start + 1] <= '9')) {
        std::istringstream source(input);
        source.imbue(std::locale::classic());
        double number;
        if (source >> number && source.eof() && std::isfinite(number)) {
            return fm_sheet_set_number(workbook, 0, row, 0, number) == FM_STATUS_OK;
        }
    }
    return fm_sheet_set_text(workbook, 0, row, 0, output.c_str()) == FM_STATUS_OK;
}

void PinLocalTime(fm_workbook_t* workbook) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &now) != 0) return;
#else
    if (!localtime_r(&now, &local)) return;
#endif
    const fm_civil_time_t time{local.tm_year + 1900, local.tm_mon + 1,
        local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec};
    fm_workbook_set_pinned_now(workbook, &time);
}

struct FormulaCell {
    bool formula = false;
    std::string unknown;
    std::vector<size_t> dependencies;
};

std::vector<size_t> CountCyclicDependencies(const std::vector<FormulaCell>& cells) {
    std::vector<size_t> remaining(cells.size());
    std::vector<std::vector<size_t>> dependents(cells.size());
    std::vector<size_t> pending;
    for (size_t row = 0; row < cells.size(); ++row) {
        remaining[row] = cells[row].dependencies.size();
        if (remaining[row] == 0) pending.push_back(row);
        for (const auto dependency : cells[row].dependencies) dependents[dependency].push_back(row);
    }
    // Peeling off rows whose dependencies are already resolved leaves cycles
    // and any formulas that depend on them.
    while (!pending.empty()) {
        const size_t row = pending.back();
        pending.pop_back();
        for (const auto dependent : dependents[row]) {
            if (--remaining[dependent] == 0) pending.push_back(dependent);
        }
    }
    return remaining;
}

} // namespace

ActionVariableResolver::ActionVariableResolver(const ActionVariables& variables,
    std::string_view option_id) {
    const auto* option = FindActionOption(variables, option_id);
    option_name_ = option ? option->name : "Default";
    enabled_ = variables.enabled || !variables.definitions.empty() || !variables.options.empty();
    if (!enabled_) return;

    const size_t count = variables.definitions.size();
    std::vector<const std::string*> inputs;
    inputs.reserve(count);
    std::map<std::string_view, size_t> rows;
    bool has_formulas = false;
    for (const auto& variable : variables.definitions) {
        rows.emplace(variable.name, inputs.size());
        const auto* input = &variable.input;
        if (option) {
            const auto override = option->overrides.find(variable.id);
            if (override != option->overrides.end()) input = &override->second;
        }
        inputs.push_back(input);
        if (!input->empty() && input->front() == '=') has_formulas = true;
    }
    if (!has_formulas) {
        for (size_t row = 0; row < count; ++row) {
            const auto& input = *inputs[row];
            results_[variables.definitions[row].name].text =
                !input.empty() && input.front() == '\'' ? input.substr(1) : input;
        }
        return;
    }

    fm_workbook_t* raw = nullptr;
    const auto created = fm_workbook_create_default(&raw);
    const std::unique_ptr<fm_workbook_t, decltype(&fm_workbook_destroy)> workbook(raw, fm_workbook_destroy);
    if (created != FM_STATUS_OK || fm_workbook_set_calc_mode(raw, FM_CALC_MODE_MANUAL) != FM_STATUS_OK) {
        for (const auto& variable : variables.definitions) {
            results_[variable.name].error = "Could not create the formula workbook";
        }
        return;
    }
    PinLocalTime(raw);
    std::vector<FormulaCell> cells(count);
    for (size_t row = 0; row < count; ++row) {
        const auto& input = *inputs[row];
        auto& result = results_[variables.definitions[row].name];
        auto& cell = cells[row];
        cell.formula = !input.empty() && input.front() == '=';
        if (!cell.formula) {
            if (!SetLiteral(raw, static_cast<uint32_t>(row), input, result.text)) {
                result.error = "Could not load the value";
            }
            continue;
        }
        const auto formula = TransformReferences(input, true, false, [&](std::string_view name) {
            const auto found = rows.find(name);
            if (found == rows.end()) {
                if (cell.unknown.empty()) cell.unknown = Reference(name);
                return std::string("_TextLT_Unknown_Variable");
            }
            cell.dependencies.push_back(found->second);
            return "$A$" + std::to_string(found->second + 1);
        });
        if (fm_sheet_set_formula(raw, 0, static_cast<uint32_t>(row), 0, formula.c_str()) != FM_STATUS_OK) {
            result.error = "Invalid formula";
            cell.dependencies.clear();
            fm_sheet_set_formula(raw, 0, static_cast<uint32_t>(row), 0, "=NA()");
        }
    }
    const auto cyclic = CountCyclicDependencies(cells);
    for (size_t row = 0; row < count; ++row) {
        if (cyclic[row] == 0) continue;
        results_[variables.definitions[row].name].error = "Circular variable reference";
        fm_sheet_set_formula(raw, 0, static_cast<uint32_t>(row), 0, "=NA()");
    }
    const auto calculation = fm_workbook_recalc(raw);
    for (size_t row = 0; row < count; ++row) {
        auto& result = results_[variables.definitions[row].name];
        const auto& cell = cells[row];
        if (!cell.formula || !result.error.empty()) continue;
        fm_value_t value{};
        if (calculation != FM_STATUS_OK ||
            fm_sheet_get_value(raw, 0, static_cast<uint32_t>(row), 0, &value) != FM_STATUS_OK) {
            result.error = "Could not calculate the formula";
        } else if (value.kind == FM_VALUE_KIND_ERROR) {
            const char* display = fm_get_error_display_name(value.u.error_code);
            result.error = display ? display : "Formula error";
            if (result.error == "#NAME?" && !cell.unknown.empty()) {
                result.error = "Unknown variable " + cell.unknown;
            }
        } else if (value.kind == FM_VALUE_KIND_TEXT) {
            result.text = value.u.text;
        } else if (value.kind != FM_VALUE_KIND_BLANK) {
            const char* display = nullptr;
            int32_t status = 0;
            if (fm_sheet_get_display_text(raw, 0, static_cast<uint32_t>(row), 0, &display, &status) == FM_STATUS_OK && display) {
                result.text = display;
            } else {
                result.error = "Could not format the formula result";
            }
        }
    }
}

const ActionVariableResult* ActionVariableResolver::Find(std::string_view name) const {
    const auto found = results_.find(name);
    return found == results_.end() ? nullptr : &found->second;
}

std::optional<std::string> ActionVariableResolver::Resolve(std::string_view content, std::string& error) const {
    error.clear();
    if (!enabled_) return std::string(content);
    auto output = TransformReferences(content, false, true, [&](std::string_view name) {
        const auto* result = Find(name);
        if (result && result->error.empty()) return result->text;
        if (error.empty()) {
            error = Reference(name) + " (" + option_name_ + "): " +
                (result ? result->error : "Unknown variable");
        }
        return std::string{};
    });
    if (!error.empty()) return std::nullopt;
    return output;
}

std::string RenameActionVariableReferences(std::string_view content,
    const ActionVariableRenames& renames, bool formula) {
    return TransformReferences(content, formula, false, [&](std::string_view name) {
        const auto found = renames.find(name);
        return Reference(found == renames.end() ? name : std::string_view(found->second));
    });
}

std::string ActionFormulaForValidation(std::string_view formula) {
    return TransformReferences(formula, true, false, [](std::string_view) { return "$A$2"; });
}

ActionVariableRenames GetActionVariableRenames(const ActionVariables& previous,
    const ActionVariables& edited) {
    std::map<std::string_view, std::string_view> original_names;
    for (const auto& variable : previous.definitions) {
        original_names.emplace(variable.id, variable.name);
    }
    ActionVariableRenames renames;
    for (const auto& variable : edited.definitions) {
        const auto original = original_names.find(variable.id);
        if (original != original_names.end() && original->second != variable.name) {
            renames.emplace(original->second, variable.name);
        }
    }
    return renames;
}

void RenameActionVariableFormulas(ActionVariables& variables, const ActionVariableRenames& renames) {
    if (renames.empty()) return;
    const auto rewrite = [&](std::string& input) {
        if (!input.empty() && input.front() == '=') {
            input = RenameActionVariableReferences(input, renames, true);
        }
    };
    for (auto& variable : variables.definitions) rewrite(variable.input);
    for (auto& option : variables.options) {
        for (auto& override : option.overrides) rewrite(override.second);
    }
}

} // namespace textlt::actions
