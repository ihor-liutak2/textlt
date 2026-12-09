#pragma once

#include <functional>
#include <memory>

#include "ftxui/component/component.hpp"
#include "sheet/pivot_calculation.hpp"

namespace textlt {

class ModalWindow;
class PivotTableContent;
struct Theme;

class PivotTableModal {
public:
    using Apply = std::function<void(PivotTable, const PivotResult&, std::optional<size_t>, std::string,
        const std::vector<PivotValueField>&)>;

    using ApplySummaries = std::function<void(size_t, const std::vector<PivotSummary>&)>;

    PivotTableModal(const Theme& theme, Apply apply, ApplySummaries apply_summaries, std::function<void()> close);
    ftxui::Component View() const;
    void Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection,
        std::optional<size_t> editing, std::vector<PivotValueSetting> native_values = {});
    void Close();
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    std::shared_ptr<PivotTableContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
