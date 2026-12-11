#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "actions/action_variable_resolver.hpp"
#include "ftxui/component/component_base.hpp"
#include "theme.hpp"

namespace textlt {

class ActionFunctionBuilder : public ftxui::ComponentBase {
public:
    using Preview = std::function<actions::ActionVariableResult(std::string_view)>;

    explicit ActionFunctionBuilder(const Theme& theme);
    ~ActionFunctionBuilder() override;
    void Begin(std::string target, std::string_view input, std::vector<std::string> names, Preview preview);
    void SetSize(int width, int height);
    void FocusSearch();
    bool DismissDropdown();
    std::optional<std::string> Formula();

    ftxui::Element OnRender() override;
    bool OnEvent(ftxui::Event event) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace textlt
