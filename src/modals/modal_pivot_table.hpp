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
    using Apply = std::function<void(PivotLocation, const PivotFields&, const Cell*, std::string,
        const std::vector<PivotValueField>&)>;

    using ApplySettings = std::function<void(size_t, const PivotEdit&)>;

    PivotTableModal(const Theme& theme, Apply apply, ApplySettings apply_settings, std::function<void()> close);
    ftxui::Component View() const;
    void Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection,
        std::optional<size_t> editing, std::optional<PivotSettings> native_settings = {});
    void Close();
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    std::shared_ptr<PivotTableContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
