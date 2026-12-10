#include "sheet/spreadsheet_component.hpp"

#include <map>
#include <string_view>
#include <utility>

#include "editor/document_session.hpp"
#include "ftxui/component/event.hpp"
#include "sheet/spreadsheet_component/grid_geometry.hpp"

namespace textlt {

using namespace ftxui;
using spreadsheet_grid::IsDragRelease;

std::optional<CellRange> SpreadsheetComponent::FillDrag::Destination() const {
    auto corner = seeds.Last();
    if (end == corner) return std::nullopt;
    if (end.row > corner.row) ++corner.row;
    else ++corner.column;
    return CellRange(corner, end);
}

std::vector<CellFillSeries> SpreadsheetComponent::FillSeriesFor(const CellRange& seeds) {
    const auto& sheet = CurrentSheet();
    if (!request_fill_ || seeds.Area() > 2 || sheet.MergedRangeAt(seeds.First()) ||
        sheet.MergedRangeAt(seeds.Last())) return {};
    return BuildCellFillSeries(sheet.TextAt(seeds.First()), seeds.IsSingleCell()
        ? std::nullopt : std::optional<std::string_view>(sheet.TextAt(seeds.Last())), fill_alphabet_);
}

bool SpreadsheetComponent::BeginFillDrag(const Event& event) {
    if (document_->read_only || editing_) return false;
    const auto seeds = Selection();
    auto choices = FillSeriesFor(seeds);
    if (choices.empty()) return false;
    auto capture = CaptureMouse(event);
    if (!capture) return false;
    const auto& sheet = CurrentSheet();
    fill_drag_.emplace(FillDrag{seeds, sheet.TextAt(seeds.First()), seeds.IsSingleCell()
        ? std::nullopt : std::optional<std::string>(sheet.TextAt(seeds.Last())), seeds.Last(),
        std::move(choices), std::move(capture)});
    viewport_.follow_selection = true;
    return true;
}

bool SpreadsheetComponent::HandleFillDrag(const Mouse& mouse) {
    const bool release = IsDragRelease(mouse);
    if (mouse.motion != Mouse::Moved && !release) return true;
    auto& drag = *fill_drag_;
    if (const auto address = DragAddress(mouse, release)) {
        const auto corner = drag.seeds.Last();
        const auto down = address->row > corner.row ? address->row - corner.row : 0;
        const auto right = address->column > corner.column ? address->column - corner.column : 0;
        const bool vertical = drag.seeds.IsSingleCell() ? down >= right : drag.seeds.First().row != corner.row;
        drag.end = {corner.row + (vertical ? down : 0), corner.column + (vertical ? 0 : right)};
    }
    if (release) {
        auto finished = std::move(drag);
        fill_drag_.reset();
        finished.capture.reset();
        FinishFillDrag(std::move(finished), mouse.x, mouse.y);
    }
    return true;
}

void SpreadsheetComponent::FinishFillDrag(FillDrag drag, int x, int y) {
    const auto destination = drag.Destination();
    if (!destination) return;
    FillRequest request{x, y, {}, 0, {}};
    auto occupied = std::make_shared<std::map<CellAddress, std::string>>();
    auto& sheet = CurrentSheet();
    destination->AllOf([&](CellAddress cell) {
        const bool locked = sheet.IsLocked(cell);
        if (locked || sheet.MergedRangeAt(cell)) {
            request.error = "Fill Series is blocked at " + CellLabel(cell) + (locked ? " (locked)." : " (merged).");
            return false;
        }
        const auto& value = sheet.TextAt(cell);
        if (!value.empty()) occupied->emplace(cell, value);
        return true;
    });
    if (request.error.empty()) {
        request.overwrite_count = occupied->size();
        const size_t first_index = drag.seeds.Area();
        const size_t last_index = first_index + destination->Area() - 1;
        const auto apply = [document = std::weak_ptr<DocumentSession>(document_), sheet_id = active_sheet_id_,
            seeds = drag.seeds, destination = *destination, first = std::move(drag.first), second = std::move(drag.second),
            occupied, first_index, report_error = report_error_](const CellFillSeries& series) {
            const auto target = document.lock();
            if (!target || target->read_only || !target->spreadsheet) return false;
            const auto sheet_index = target->spreadsheet->FindSheet(sheet_id);
            const auto& workbook = *target->spreadsheet;
            if (!sheet_index || workbook.HasPivotOutput(sheet_id, destination)) return false;
            auto& target_sheet = target->spreadsheet->At(*sheet_index);
            if (target_sheet.TextAt(seeds.First()) != first || target_sheet.MergedRangeAt(seeds.First()) ||
                (second && (target_sheet.TextAt(seeds.Last()) != *second || target_sheet.MergedRangeAt(seeds.Last())))) {
                return false;
            }
            std::vector<std::pair<CellAddress, std::string>> values;
            values.reserve(destination.Area());
            size_t index = first_index;
            const bool valid = destination.AllOf([&](CellAddress cell) {
                const auto existing = occupied->find(cell);
                const auto& current = target_sheet.TextAt(cell);
                if (existing == occupied->end() ? !current.empty() : current != existing->second) return false;
                auto value = series.value_at(index++);
                if (!value) return false;
                values.emplace_back(cell, std::move(*value));
                return true;
            });
            if (!valid) return false;
            const auto changed = target_sheet.ApplyFill(std::move(values), series.numeric);
            if (!changed) return false;
            if (*changed) {
                if (!SyncWorkbook(*target, report_error)) return false;
                target->spreadsheet->MarkUntrackedEdit(sheet_id);
                target->spreadsheet->MarkPivotSourceChanged(sheet_id, destination);
            }
            return true;
        };
        for (auto& series : drag.choices) {
            const auto last_value = series.value_at(last_index);
            if (!last_value) continue;
            auto label = series.name + " → " + *last_value;
            request.choices.push_back({std::move(label), [apply, series = std::move(series)] { return apply(series); }});
        }
        if (request.choices.empty()) request.error = "The series is out of range at " + CellLabel(destination->Last()) + ".";
    }
    request_fill_(std::move(request));
}

} // namespace textlt
