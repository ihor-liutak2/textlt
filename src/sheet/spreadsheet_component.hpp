#pragma once

#include <functional>
#include <memory>
#include <optional>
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
    bool SelectCellAt(int x, int y);
    const std::string& SelectedCellText();
    NumberFormat SelectedCellFormat();
    void ApplyCellFormat(NumberFormat format);
    void ClearSelectedCell();
    std::function<void(std::string)> CellPasteTarget() const;
    bool Edits(const DocumentSession* document) const;
    SpreadsheetViewOptions ViewOptions() const { return options_; }
    void SetViewOptions(SpreadsheetViewOptions options) { options_ = options; }
    std::string AddressLabel() const;
    const ftxui::Box& Bounds() const { return bounds_; }
    bool HasMouseDrag() const { return scrollbar_drag_ || resize_drag_; }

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
    struct GridSpan {
        size_t index;
        int first;
        int last;
        bool complete;

        bool Contains(int coordinate) const { return coordinate >= first && coordinate <= last; }
    };
    struct ResizeDrag {
        bool column;
        size_t index;
        int start;
        int initial_size;
        ftxui::CapturedMouse capture;
    };
    struct Scrollbar {
        ftxui::Box box{0, -1, 0, -1};
        ScrollbarMetrics metrics{0, 0, 0};
    };

    ftxui::Element OnRender() override;
    Sheet& CurrentSheet();
    int RowResizeEdge(const GridSpan& row) const;
    void SelectSheet(size_t index);
    bool HandleSheetTabs(int x, int y);
    bool SelectGridPosition(int x, int y, bool allow_headers);
    void BeginEdit();
    void MoveSelection(int rows, int columns);
    bool HandleResizeMouse(const ftxui::Event& event);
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
    std::vector<GridSpan> grid_rows_;
    std::vector<GridSpan> grid_columns_;
    std::optional<ResizeDrag> resize_drag_;
    ftxui::Box input_box_;
    Scrollbar vertical_scrollbar_;
    Scrollbar horizontal_scrollbar_;
    ftxui::CapturedMouse scrollbar_drag_;
    bool dragging_horizontal_ = false;
    int scrollbar_grab_ = 0;
};

} // namespace textlt
