#pragma once
#include "sheet/spreadsheet_table.hpp"
#include "ftxui/component/component.hpp"

namespace textlt {
class ModalWindow;
class SheetTableContent;
struct Theme;
class SheetTableModal {
public:
    SheetTableModal(const Theme&, std::function<void()> close);
    ftxui::Component View() const;
    ftxui::Element Render();
    void Open(ftxui::Box anchor, TableEdit, std::function<void(const TableEdit&)>);
    void Close();
    bool IsOpen() const { return open_; }
private:
    bool open_ = false;
    ftxui::Box anchor_, popup_;
    ftxui::Component view_;
    std::function<void()> close_;
    std::shared_ptr<SheetTableContent> content_;
    std::shared_ptr<ModalWindow> window_;
};
}
