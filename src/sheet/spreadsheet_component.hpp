#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/box.hpp"
#include "sheet/cell_fill_series.hpp"
#include "sheet/spreadsheet_session.hpp"
#include "sheet/cell_visuals.hpp"
#include "ui_scrollbar.hpp"

namespace textlt {

class DocumentSession;
struct ChartChange;
struct Theme;

class SpreadsheetComponent : public ftxui::ComponentBase {
    const FormulonWorkbook* visual_book_ = nullptr;
    uint64_t visual_revision_ = 0;
    size_t visual_sheet_ = 0;
    CellRange visual_range_{{}, {}};
    VisualMap visuals_;
public:
    enum class SelectionState { Off, On, Mixed };

    struct FillChoice {
        std::string label;
        std::function<bool()> apply;
    };
    struct FillRequest {
        int x;
        int y;
        std::string error;
        size_t overwrite_count = 0;
        std::vector<FillChoice> choices;
    };
    using RequestFill = std::function<void(FillRequest)>;
    using RecordCellEdit = std::function<void(const std::shared_ptr<DocumentSession>&, uint64_t, CellAddress,
        Cell, Cell)>;

    explicit SpreadsheetComponent(const Theme& theme, RequestFill request_fill = {},
        std::function<void(std::string)> report_error = {}, RecordCellEdit record_cell_edit = {},
        std::function<void()> request_insert_function = {});
    void SetFillAlphabet(std::string alphabet) { fill_alphabet_ = std::move(alphabet); }

    void Bind(std::shared_ptr<DocumentSession> document);
    bool CommitEdit();
    bool CanInsertFunction();
    bool InsertFunction(std::string expression);
    void BeginFormulaRangePick();
    CellRange EndFormulaRangePick();
    void PasteText(std::string text);
    bool IsEditing() const { return editing_; }
    bool SelectContextCellAt(int x, int y);
    std::optional<SheetAxisRange> AxisHeaderAt(int x, int y) const;
    bool SelectAxisHeader(SheetAxisRange header, bool extend, bool keep_selection);
    std::optional<SheetAxisRange> AxisSelection() const { return axis_selection_; }
    void UpdateAfterAxisEdit();
    void SetPendingAxisCut(std::optional<SheetAxisRange> cut) { pending_axis_cut_ = cut; }
    std::optional<size_t> SheetTabAt(int x, int y) const;
    void SelectSheet(size_t index);
    bool HasCellRange() const;
    uint32_t DrawingId() const { return drawing_id_; }
    void SelectDrawing(uint32_t id) { drawing_id_ = id; }
    std::function<void(ChartChange)> record_chart;
    std::function<void()> open_filter;
    std::function<void()> edit_chart;
    std::shared_ptr<DocumentSession> BoundDocument() const { return document_; }
    uint64_t ActiveSheetId() const { return active_sheet_id_; }
    CellRange SelectedRange() const { return Selection(); }
    CellAddress SelectedAddress() const { return viewport_.selected; }
    bool SelectSearchCell(CellAddress address);
    static std::string CellLabel(CellAddress address);
    std::optional<std::string> GridCellValue(const Cell& cell) const;
    std::optional<size_t> SelectedPivot() const;
    bool CanRefreshPivot() const;
    void UseCompactGrid();
    bool CanEditSelection();
    bool CanChangeSheetLayout() const;
    const std::string& SelectedCellText();
    NumberFormat SelectedCellFormat();
    SelectionState SelectionWrap();
    SelectionState SelectionLock();
    bool SelectionBorderHidden(CellSide side);
    bool CanEditSelectionBorder(CellSide side);
    void SetSelectionWrap(bool wrap);
    void SetSelectionLocked(bool locked);
    void ToggleSelectionBorder(CellSide side);
    bool CanMergeSelection();
    bool CanUnmergeSelection();
    bool MergeWouldDiscardValues();
    std::function<void(bool)> MergeSelectionTarget() const;
    void UnmergeSelection();
    void ApplyCellFormat(NumberFormat format, std::optional<CellBorderEdit> border = {});
    void ClearSelectedCell();
    std::function<void(std::string)> CellPasteTarget() const;
    bool Edits(const DocumentSession* document) const;
    SpreadsheetViewOptions ViewOptions() const { return options_; }
    SpreadsheetViewOptions DefaultViewOptions() const;
    void SetViewOptions(SpreadsheetViewOptions options) { options_ = options; }
    std::string AddressLabel() const;
    ftxui::Box SelectedCellBox() const;
    const ftxui::Box& Bounds() const { return bounds_; }
    bool HasMouseDrag() const { return scrollbar_drag_ || resize_drag_ || selection_drag_ || fill_drag_; }

    bool Focusable() const override { return true; }
    bool OnEvent(ftxui::Event event) override;

private:
    class GridNode;
    class SheetTabsNode;
    struct Viewport {
        CellAddress anchor;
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
    struct FormulaRangePick {
        Viewport viewport;
        std::optional<SheetAxisRange> axis;
    };
    struct ResizeDrag {
        bool column;
        size_t index;
        int start;
        int initial_size;
        int displayed_size;
        ftxui::CapturedMouse capture;
    };
    struct Scrollbar {
        ftxui::Box box{0, -1, 0, -1};
        ScrollbarMetrics metrics{0, 0, 0};
    };
    struct FillDrag {
        CellRange seeds;
        std::string first;
        std::optional<std::string> second;
        CellAddress end;
        std::vector<CellFillSeries> choices;
        ftxui::CapturedMouse capture;

        std::optional<CellRange> Destination() const;
    };

    ftxui::Element OnRender() override;
    ftxui::Element RenderGrid();
    ftxui::Element RenderSheetTabs();
    static std::string ColumnLabel(size_t column);
    static std::string AxisAddress(SheetAxisRange axis);
    static std::string DisplayText(std::string_view value, int width);
    static std::vector<std::string> CellLines(std::string_view value, int width, int height, bool wrap);
    int ColumnWidth(const Sheet& sheet, size_t column) const;
    int RangeWidth(const Sheet& sheet, const CellRange& range) const;
    int RowGutterWidth() const;
    bool ShowsFormula(const Cell& cell) const { return options_.show_formulas && !cell.formula.empty(); }
    Sheet& CurrentSheet();
    CellRange Selection() const;
    void MarkChanged();
    static std::optional<bool> EditCell(const std::shared_ptr<DocumentSession>& document, uint64_t sheet, CellAddress address,
        std::string text, const std::function<void(std::string)>& report_error, const RecordCellEdit& record);
    static bool SyncWorkbook(DocumentSession& document, const std::function<void(std::string)>& report_error);
    int RowHeight(size_t row);
    int RowResizeEdge(const GridSpan& row) const;
    bool HandleSheetTabs(int x, int y);
    bool SelectGridPosition(int x, int y, bool context_menu);
    void BeginEdit();
    bool ShowInsertFunctionButton();
    void MoveSelection(int rows, int columns, bool extend = false);
    bool HandleResizeMouse(const ftxui::Event& event);
    bool HandleScrollbarMouse(const ftxui::Event& event);
    bool HandleSelectionDrag(const ftxui::Mouse& mouse);
    std::optional<CellAddress> DragAddress(const ftxui::Mouse& mouse, bool release) const;
    std::vector<CellFillSeries> FillSeriesFor(const CellRange& seeds);
    bool BeginFillDrag(const ftxui::Event& event);
    bool HandleFillDrag(const ftxui::Mouse& mouse);
    void FinishFillDrag(FillDrag drag, int x, int y);
    bool HandleMouse(ftxui::Event event);

    const Theme& theme_;
    RequestFill request_fill_;
    std::function<void(std::string)> report_error_;
    RecordCellEdit record_cell_edit_;
    std::function<void()> request_insert_function_;
    std::string fill_alphabet_;
    std::shared_ptr<DocumentSession> document_;
    Viewport viewport_;
    std::optional<FormulaRangePick> formula_range_pick_;
    std::optional<SheetAxisRange> axis_selection_;
    std::optional<SheetAxisRange> pending_axis_cut_;
    size_t axis_anchor_ = 0;
    ftxui::Component input_;
    std::string draft_;
    Cell original_;
    int cursor_ = 0;
    bool editing_ = false;
    bool compact_grid_ = false;
    SpreadsheetViewOptions options_;
    size_t active_sheet_ = 0;
    uint64_t active_sheet_id_ = 0;
    uint32_t drawing_id_ = 0;
    std::function<uint32_t(int, int)> hit_drawing_;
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
    ftxui::Box insert_function_box_{0, -1, 0, -1};
    Scrollbar vertical_scrollbar_;
    Scrollbar horizontal_scrollbar_;
    ftxui::CapturedMouse scrollbar_drag_;
    ftxui::CapturedMouse selection_drag_;
    std::optional<FillDrag> fill_drag_;
    ftxui::Box fill_handle_{0, -1, 0, -1};
    bool dragging_horizontal_ = false;
    int scrollbar_grab_ = 0;
};

} // namespace textlt
