#pragma once

#include <functional>
#include <memory>
#include <string>

#include "ftxui/component/component.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {

class ModalWindow;
struct Theme;

class SpreadsheetCellFormatModal {
public:
    SpreadsheetCellFormatModal(const Theme& theme, std::function<void(NumberFormat, std::optional<CellBorderEdit>)> apply,
        std::function<void()> close);

    ftxui::Component View() const;
    void Open(NumberFormat format, std::string address);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    int category_ = 0;
    std::string code_;
    std::string address_;
    NumberFormat original_;
    bool edit_border_ = false;
    int side_ = 0;
    int style_ = 1;
    std::string color_;
    std::string error_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
