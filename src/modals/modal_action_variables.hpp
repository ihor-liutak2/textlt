#pragma once

#include <functional>
#include <memory>
#include <optional>

#include "actions/action_model.hpp"
#include "modals/modal_window.hpp"

namespace textlt {

class ActionVariablesModalContent;

class ActionVariablesModal {
public:
    using Submit = std::function<bool(const actions::ActionVariables&, std::string&)>;
    explicit ActionVariablesModal(const Theme* theme);
    void Open(const actions::ActionVariables& variables, Submit submit);
    void SetAvailableWidth(int columns);
    void Close();
    bool IsOpen() const { return open_; }
    ftxui::Component View() const { return view_; }
    bool OnEvent(ftxui::Event event);

private:
    void SyncFooter();
    bool open_ = false;
    std::optional<bool> formula_footer_;
    std::shared_ptr<ActionVariablesModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
    ftxui::Component view_;
};

} // namespace textlt
