#pragma once

#include <functional>
#include <memory>

#include "ftxui/component/component.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {

class ModalWindow;
class SheetSortContent;
struct Theme;

class SheetSortModal {
public:
    using Apply = std::function<void(const SheetSortOptions&)>;

    SheetSortModal(const Theme& theme, std::function<void()> close);
    ftxui::Component View() const;
    void Open(CellRange range, SheetSortKey key, Apply apply);
    void Close();
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    std::shared_ptr<SheetSortContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
