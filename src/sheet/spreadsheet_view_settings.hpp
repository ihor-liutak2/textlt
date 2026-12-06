#pragma once

#include <functional>
#include <memory>

#include "ftxui/component/component.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {

class ModalWindow;
struct Theme;

class SpreadsheetViewSettingsModal {
public:
    SpreadsheetViewSettingsModal(const Theme& theme, std::function<void(SpreadsheetViewOptions)> apply,
        std::function<void()> close);

    ftxui::Component View() const;
    void Open(SpreadsheetViewOptions options);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    SpreadsheetViewOptions options_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
