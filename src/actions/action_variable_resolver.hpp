#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "actions/action_model.hpp"

namespace textlt::actions {

struct ActionVariableResult {
    std::string text;
    std::string error;
};

class ActionVariableResolver {
public:
    ActionVariableResolver(const ActionVariables& variables, std::string_view option_id);
    const ActionVariableResult* Find(std::string_view name) const;
    std::optional<std::string> Resolve(std::string_view content, std::string& error) const;

private:
    bool enabled_ = false;
    std::string option_name_;
    std::map<std::string, ActionVariableResult, std::less<>> results_;
};

using ActionVariableRenames = std::map<std::string, std::string, std::less<>>;
ActionVariableRenames GetActionVariableRenames(const ActionVariables& previous,
    const ActionVariables& edited);
void RenameActionVariableFormulas(ActionVariables& variables, const ActionVariableRenames& renames);
std::string ActionFormulaForValidation(std::string_view formula);
std::string RenameActionVariableReferences(std::string_view content,
    const ActionVariableRenames& renames, bool formula);

} // namespace textlt::actions
