#pragma once

#include <functional>
#include <memory>
#include <string>

#include "ftxui/component/component.hpp"

namespace textlt {

class ModalWindow;
struct Theme;

class SpreadsheetRenameModal {
public:
    using Apply = std::function<void(const std::string&)>;

    SpreadsheetRenameModal(const Theme& theme, std::function<void()> close);
    ftxui::Component View() const;
    void Open(std::string name, Apply apply);
    void Close();
    bool IsOpen() const { return static_cast<bool>(apply_); }

private:
    void Submit();

    std::string name_;
    std::string error_;
    Apply apply_;
    std::function<void()> close_;
    ftxui::Component input_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
