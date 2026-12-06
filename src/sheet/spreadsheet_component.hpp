#pragma once

#include <memory>
#include <string>
#include <utility>

#include "ftxui/component/component.hpp"
#include "ftxui/screen/box.hpp"
#include "sheet/spreadsheet_session.hpp"
#include "ui_scrollbar.hpp"

namespace textlt {

class DocumentSession;
struct Theme;

class SpreadsheetComponent : public ftxui::ComponentBase {
public:
    explicit SpreadsheetComponent(const Theme& theme);

    void Bind(std::shared_ptr<DocumentSession> document);
    void CommitEdit();
    void PasteText(std::string text);
    bool Edits(const DocumentSession* document) const;
    SpreadsheetViewOptions ViewOptions() const { return options_; }
    void SetViewOptions(SpreadsheetViewOptions options) { options_ = options; }
    size_t ActiveSheetIndex() const { return active_sheet_; }
    std::string AddressLabel() const;
    const ftxui::Box& Bounds() const { return bounds_; }
    bool IsDraggingScrollbar() const { return static_cast<bool>(scrollbar_drag_); }

    bool Focusable() const override { return true; }
    bool OnEvent(ftxui::Event event) override;

private:
    class GridNode;
    class SheetTabsNode;
    struct Viewport {
        CellAddress selected;
        size_t first_row = 0;
        size_t first_column = 0;
        size_t visible_rows = 1;
        size_t visible_columns = 1;
        size_t scroll_rows = 0;
        size_t scroll_columns = 0;
        bool follow_selection = true;
    };
    struct Scrollbar {
        ftxui::Box box{0, -1, 0, -1};
        ScrollbarMetrics metrics{0, 0, 0};
    };

    ftxui::Element OnRender() override;
    Sheet& CurrentSheet();
    int GridRowStep() const { return options_.horizontal_gridlines ? 2 : 1; }
    void SelectSheet(size_t index);
    bool HandleSheetTabs(int x, int y);
    void BeginEdit();
    void KeepSelectionVisible();
    void MoveSelection(int rows, int columns);
    bool HandleScrollbarMouse(const ftxui::Event& event);
    bool HandleMouse(ftxui::Event event);

    const Theme& theme_;
    std::shared_ptr<DocumentSession> document_;
    Viewport viewport_;
    ftxui::Component input_;
    std::string draft_;
    std::string original_;
    int cursor_ = 0;
    bool editing_ = false;
    SpreadsheetViewOptions options_;
    size_t active_sheet_ = 0;
    size_t first_sheet_tab_ = 0;
    size_t visible_sheet_tabs_ = 0;
    bool reveal_active_sheet_ = true;
    ftxui::Box sheet_tabs_box_;
    ftxui::Box previous_sheet_box_;
    ftxui::Box next_sheet_box_;
    ftxui::Box add_sheet_box_;
    std::vector<std::pair<ftxui::Box, size_t>> sheet_tab_boxes_;
    CellAddress draft_address_;
    ftxui::Box bounds_;
    ftxui::Box grid_box_;
    ftxui::Box input_box_;
    Scrollbar vertical_scrollbar_;
    Scrollbar horizontal_scrollbar_;
    ftxui::CapturedMouse scrollbar_drag_;
    bool dragging_horizontal_ = false;
    int scrollbar_grab_ = 0;
};

} // namespace textlt
