#include "app.hpp"
#include "sheet/formulon_workbook.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace textlt {
namespace {

constexpr size_t kMaxSpreadsheetHistory = 16;
constexpr size_t kMaxClipboardFields = 100'000;

std::optional<std::string> ClipboardTsv(size_t rows, size_t columns, const SheetCells& cells, bool cell_range) {
    constexpr size_t max_bytes = 2 * 1024 * 1024;
    if (rows > kMaxClipboardFields / columns) return {};
    constexpr std::string_view bom = "\xef\xbb\xbf";
    std::string text;
    for (size_t row = 0; row < rows; ++row) {
        if (row) text += '\n';
        for (size_t column = 0; column < columns; ++column) {
            if (column) text += '\t';
            if (text.size() >= max_bytes) return {};
            const auto found = cells.find({row, column});
            std::string_view value;
            if (found != cells.end()) {
                const auto& cell = found->second;
                value = cell_range && !cell.formula.empty() ? cell.formula : cell.text;
            }
            if (value.size() > max_bytes - text.size()) return {};
            if ((cell_range && columns == 1 && value.empty()) ||
                (cell_range && row == 0 && column == 0 && value.substr(0, bom.size()) == bom) ||
                value.find_first_of("\t\r\n\"") != std::string::npos) {
                text += '"';
                for (char character : value) {
                    if (character == '"') text += '"';
                    text += character;
                }
                text += '"';
            } else {
                text += value;
            }
            if (text.size() >= max_bytes) return {};
        }
    }
    return text;
}

std::string AxisLabel(SheetAxisRange range) {
    const auto singular = range.axis == SheetAxis::Row ? "Row" : "Column";
    return range.count == 1 ? singular : std::to_string(range.count) + " " + singular + "s";
}

} // namespace

void TextltApp::OpenSpreadsheetAxisMenu(int x, int y, const std::shared_ptr<SpreadsheetComponent>& pane,
    SheetAxisRange range) {
    const auto document = pane->BoundDocument();
    const auto id = pane->ActiveSheetId();
    const auto& workbook = *document->spreadsheet;
    const auto can_edit = [&](SheetAxisRange target, SheetAxisEdit edit) {
        return !document->read_only && workbook.CanEditAxis(id, target, edit);
    };
    const SheetAxisRange after{range.axis, range.first + range.count, range.count};
    const auto label = AxisLabel(range);
    const auto row = range.axis == SheetAxis::Row;
    editor_context_menu_.Open(x, y, {
        {"cut", "Cut " + label, can_edit(range, SheetAxisEdit::Replace)},
        {"copy", "Copy " + label},
        {"paste", row ? "Paste Row" : "Paste Column", !document->read_only},
        {},
        {"before", "Insert " + label + (row ? " Above" : " Left"), can_edit(range, SheetAxisEdit::Insert)},
        {"after", "Insert " + label + (row ? " Below" : " Right"), can_edit(after, SheetAxisEdit::Insert)},
        {"delete", "Delete " + label, can_edit(range, SheetAxisEdit::Delete)},
    }, [this, target = std::weak_ptr<DocumentSession>(document), id, range, after](const std::string& action) {
        const auto current = target.lock();
        if (!current || !current->spreadsheet) return;
        if (action == "copy" || action == "cut") CopySpreadsheetAxis(current, id, range, action == "cut");
        else if (action == "paste") PasteSpreadsheetAxis(current, id, range);
        else if (action == "delete") EditSpreadsheetAxis(current, id, range, SheetAxisEdit::Delete);
        else EditSpreadsheetAxis(current, id, action == "before" ? range : after, SheetAxisEdit::Insert);
    });
}

void TextltApp::CopySpreadsheetAxis(const std::shared_ptr<DocumentSession>& document, uint64_t id,
    SheetAxisRange range, bool cut) {
    if (!CommitSpreadsheetEdits(document.get())) return;
    const auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(id);
    if (!index || !range.Valid() || (cut && (document->read_only || !book.CanEditAxis(id, range, SheetAxisEdit::Replace)))) return;
    auto cells = book.At(*index).CopyAxisCells(range);
    size_t rows = range.axis == SheetAxis::Row ? range.count : 1;
    size_t columns = range.axis == SheetAxis::Column ? range.count : 1;
    for (const auto& [address, cell] : cells) {
        rows = std::max(rows, address.row + 1);
        columns = std::max(columns, address.column + 1);
    }
    auto tsv = ClipboardTsv(rows, columns, cells, false);
    if (tsv && !clipboard_controller_.WriteText(*tsv)) tsv.reset();
    cell_clipboard_.reset();
    ++spreadsheet_clipboard_generation_;
    axis_clipboard_ = AxisClipboard{range, std::move(cells), document, id, book.date1904, cut, !cut, std::move(tsv)};
    active_action_ = cut ? "Cut ready to paste" : "Copied " + AxisLabel(range);
}

void TextltApp::CopySpreadsheetCell(bool cut) {
    const auto pane = ActiveSpreadsheet();
    const auto document = ActiveSessionPtr();
    if (!pane || !document) return;
    const auto id = pane->ActiveSheetId();
    if (const auto headers = pane->AxisSelection()) {
        CopySpreadsheetAxis(document, id, *headers, cut);
        return;
    }
    if (cut && !pane->CanEditSelection()) return;
    if (!CommitSpreadsheetEdits(document.get())) return;
    const bool single = !pane->HasCellRange();
    const auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(id);
    if (!index) return;
    const auto& sheet = book.At(*index);
    const auto address = sheet.ContentAddress(pane->SelectedAddress());
    const auto& text_at_selection = pane->SelectedCellText();
    const bool plain = single && text_at_selection.find_first_of("\t\r\n") == std::string::npos;
    if (plain && sheet.CellAt(address).formula.empty()) {
        if (!clipboard_controller_.WriteText(text_at_selection)) {
            NotifyError(ClipboardController::kWriteFailed);
            return;
        }
        cell_clipboard_.reset();
        axis_clipboard_.reset();
        ++spreadsheet_clipboard_generation_;
        if (cut) pane->ClearSelectedCell();
        return;
    }

    const auto range = single ? CellRange(address, address) : pane->SelectedRange();
    if (range.Area() > kMaxClipboardFields) {
        NotifyWarning("The selected range is too large to copy to the clipboard.");
        return;
    }
    if (cut && !single && !book.CanReplaceCells(id, range)) {
        NotifyWarning("The cut range includes protected cells, merged cells, or pivot output.");
        return;
    }
    const auto first = range.First();
    const auto last = range.Last();
    const auto originals = sheet.CellsIn(range);
    SheetCells cells;
    for (const auto& [address, cell] : originals) {
        if (cell.text.empty() && cell.formula.empty()) continue;
        cells.emplace(CellAddress{address.row - first.row, address.column - first.column},
            Cell{cell.text, cell.kind, cell.format, {}, cell.formula});
    }
    auto text = plain ? std::optional<std::string>(text_at_selection)
        : ClipboardTsv(last.row - first.row + 1, last.column - first.column + 1, cells, true);
    if (!text) {
        NotifyWarning("The selected cells exceed the clipboard size limit.");
        return;
    }
    if (!clipboard_controller_.WriteText(*text)) {
        NotifyError(ClipboardController::kWriteFailed);
        return;
    }
    axis_clipboard_.reset();
    ++spreadsheet_clipboard_generation_;
    cell_clipboard_ = CellClipboard{std::move(*text), std::move(cells), range, book.date1904, cut};
    try {
        if (cut && single) {
            pane->ClearSelectedCell();
        } else if (cut && !cell_clipboard_->cells.empty()) {
            AxisSnapshot change{sheet, sheet, {range}};
            for (const auto& [address, cell] : originals) {
                change.after.LoadCell(address, Cell{{}, Cell::Kind::Text, cell.format, cell.layout});
            }
            AxisTransaction transaction;
            transaction.push_back({document, id, book.date1904, std::move(change)});
            CommitAxisTransaction(std::move(transaction));
        }
        active_action_ = cut ? "Cut cells" : "Copied cells";
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

void TextltApp::PasteSpreadsheetCell(std::optional<std::string> supplied, bool paste_plain_text_as_draft) {
    const auto pane = ActiveSpreadsheet();
    const auto document = ActiveSessionPtr();
    if (!pane || !document || document->read_only) return;
    const auto id = pane->ActiveSheetId();
    if (const auto headers = pane->AxisSelection()) {
        PasteSpreadsheetAxis(document, id, *headers, std::move(supplied));
        return;
    }
    const bool editing = pane->IsEditing() && paste_plain_text_as_draft;
    if (!editing && !CommitSpreadsheetEdits(document.get())) return;
    const auto index = document->spreadsheet->FindSheet(id);
    if (!index) return;
    const auto start = pane->SelectedAddress();
    const auto paste = [this, target = std::weak_ptr<DocumentSession>(document), id, start,
        revision = document->spreadsheet->At(*index).AxisRevision(), editing, paste_plain_text_as_draft,
        generation = spreadsheet_clipboard_generation_, explicit_external = supplied.has_value(),
        single_cell = pane->CellPasteTarget()](std::optional<std::string> text) {
        try {
            if (!text || text->empty()) {
                throw std::runtime_error(text ? "Clipboard has no text." : "Could not read the clipboard.");
            }
            const auto document = target.lock();
            const auto& open = document_workspace_.OpenSessions();
            if (!document || document->read_only || !document->spreadsheet ||
                std::find(open.begin(), open.end(), document) == open.end()) {
                throw std::runtime_error("The paste destination workbook is unavailable.");
            }
            auto& book = *document->spreadsheet;
            const auto index = book.FindSheet(id);
            if (!index || book.At(*index).AxisRevision() != revision) {
                throw std::runtime_error("The paste destination worksheet changed.");
            }
            if (generation != spreadsheet_clipboard_generation_) {
                throw std::runtime_error("The clipboard changed before the paste completed.");
            }
            const bool plain = text->find_first_of("\t\r\n") == std::string::npos;
            bool internal = !explicit_external && cell_clipboard_ && cell_clipboard_->text == *text;
#ifdef _WIN32
            // CF_UNICODETEXT uses CRLF, including line breaks inside quoted cells.
            if (!explicit_external && !internal && cell_clipboard_) {
                internal = ClipboardController::NormalizeText(cell_clipboard_->text) ==
                    ClipboardController::NormalizeText(*text);
            }
#endif
            if (editing || (!internal && plain && paste_plain_text_as_draft)) {
                const auto pane = ActiveSpreadsheet();
                if (!pane || !pane->Edits(document.get()) || pane->ActiveSheetId() != id ||
                    !(pane->SelectedAddress() == start) || pane->IsEditing() != editing || pane->AxisSelection()) {
                    throw std::runtime_error("The paste destination changed.");
                }
                pane->PasteText(ClipboardController::NormalizeText(*text));
            } else if (internal && cell_clipboard_->range.IsSingleCell() && !cell_clipboard_->cells.empty() &&
                       !cell_clipboard_->cells.begin()->second.formula.empty()) {
                const auto& formula = cell_clipboard_->cells.begin()->second.formula;
                const auto destination = book.At(*index).ContentAddress(start);
                single_cell(cell_clipboard_->cut ? formula
                    : ShiftCopiedFormula(formula, cell_clipboard_->range.First(), destination));
            } else if (!internal && plain) {
                single_cell(std::move(*text));
            } else {
                if (!CommitSpreadsheetEdits(document.get())) return;
                std::optional<Sheet> parsed;
                if (!internal) parsed = CsvCodec::DecodeClipboardTsv(*text);
                const size_t rows = internal
                    ? cell_clipboard_->range.Last().row - cell_clipboard_->range.First().row + 1
                    : parsed->RowCount();
                const size_t columns = internal
                    ? cell_clipboard_->range.Last().column - cell_clipboard_->range.First().column + 1
                    : parsed->ColumnCount();
                if (!rows || !columns) throw std::runtime_error("Clipboard has no cells.");
                const CellRange range(start, {start.row + rows - 1, start.column + columns - 1});
                if (!book.CanReplaceCells(id, range)) {
                    throw std::runtime_error("The paste range includes protected cells, merged cells, pivot output, or exceeds worksheet limits.");
                }
                const auto& source = internal ? cell_clipboard_->cells : parsed->Cells();
                const auto& sheet = book.At(*index);
                AxisSnapshot change{sheet, sheet, {range}};
                const auto originals = sheet.CellsIn(range);
                for (const auto& [address, cell] : originals) {
                    if (source.find({address.row - start.row, address.column - start.column}) == source.end()) {
                        change.after.LoadCell(address, Cell{{}, Cell::Kind::Text, cell.format, cell.layout});
                    }
                }
                for (const auto& [offset, content] : source) {
                    const CellAddress address{start.row + offset.row, start.column + offset.column};
                    const auto& current = sheet.CellAt(address);
                    Cell cell = content;
                    if (!internal && (cell.text.empty() || cell.text.front() != '\'')) {
                        cell = ParseCellInput(std::move(cell.text), current, book.date1904);
                    } else if (internal && !RebaseCellDate(cell, cell_clipboard_->date1904, book.date1904)) {
                        throw std::runtime_error("A copied date is outside the destination workbook's date system.");
                    }
                    if (internal && !cell_clipboard_->cut && !cell.formula.empty()) {
                        const auto first = cell_clipboard_->range.First();
                        cell.formula = ShiftCopiedFormula(cell.formula,
                            {first.row + offset.row, first.column + offset.column}, address);
                    }
                    cell.format = current.format;
                    cell.layout = current.layout;
                    change.after.LoadCell(address, std::move(cell));
                }
                if (change.after.CellsIn(range) != originals) {
                    AxisTransaction transaction;
                    transaction.push_back({document, id, book.date1904, std::move(change)});
                    CommitAxisTransaction(std::move(transaction));
                }
                active_action_ = "Pasted cells";
            }
        } catch (const std::exception& error) {
            NotifyWarning(error.what());
        }
        screen_.PostEvent(ftxui::Event::Custom);
    };
    if (supplied) paste(std::move(supplied));
    else clipboard_controller_.ReadText(paste);
}

void TextltApp::PasteSpreadsheetAxis(const std::shared_ptr<DocumentSession>& document, uint64_t id,
    SheetAxisRange header, std::optional<std::string> supplied) {
    if (document->read_only) return;
    using Clip = AxisClipboard;
    const auto clipboard = axis_clipboard_;
    const auto paste = [this, destination = std::weak_ptr<DocumentSession>(document), id, header, clipboard,
        generation = spreadsheet_clipboard_generation_, explicit_external = supplied.has_value()]
        (std::optional<std::string> external) {
        try {
            if (generation != spreadsheet_clipboard_generation_) return;
            const auto target = destination.lock();
            if (!target || !target->spreadsheet || target->read_only) return;
            if (!CommitSpreadsheetEdits(target.get())) return;
            auto& book = *target->spreadsheet;
            const auto index = book.FindSheet(id);
            if (!index) return;
            const bool internal = !explicit_external && clipboard && (!external || clipboard->published == external);
            std::optional<Clip> parsed;
            std::optional<CellRange> external_bounds;
            if (!internal && external && !external->empty()) {
                auto sheet = CsvCodec::DecodeClipboardTsv(*external);
                const auto count = header.axis == SheetAxis::Row ? sheet.RowCount() : sheet.ColumnCount();
                if (count) {
                    const auto top = header.Offset({}, header.first);
                    external_bounds.emplace(top, CellAddress{top.row + sheet.RowCount() - 1,
                        top.column + sheet.ColumnCount() - 1});
                    parsed = Clip{{header.axis, 0, count}, sheet.Cells(), {}, 0, book.date1904, false, false, {}};
                }
            }
            const auto* payload = internal ? &*clipboard : parsed ? &*parsed : nullptr;
            if (!payload) throw std::runtime_error("Clipboard has no rows or columns.");
            if (payload->range.axis != header.axis) {
                throw std::runtime_error("Paste copied rows on a row header or copied columns on a column header.");
            }
            if (payload->date1904 != book.date1904) {
                throw std::runtime_error("The workbooks use different Excel date systems.");
            }
            const SheetAxisRange range{header.axis, header.first, payload->range.count};
            if (!range.Valid()) throw std::runtime_error("The destination exceeds worksheet limits.");
            const auto bounds = external_bounds.value_or(range.Cells());
            if (!book.CanReplaceCells(id, bounds)) {
                throw std::runtime_error("The destination includes protected cells or exceeds worksheet limits.");
            }

            AxisTransaction changes;
            const auto& current = book.At(*index);
            AxisSnapshot destination{current, current, {bounds}};
            if (payload->cut) {
                const auto origin = payload->origin.lock();
                if (!origin || origin->read_only || !origin->spreadsheet) {
                    throw std::runtime_error("The cut source is unavailable. Copy the cells again.");
                }
                if (!CommitSpreadsheetEdits(origin.get())) return;
                auto& source_book = *origin->spreadsheet;
                const auto source_index = source_book.FindSheet(payload->sheet);
                if (!source_index || !source_book.CanEditAxis(payload->sheet, payload->range, SheetAxisEdit::Replace) ||
                    source_book.At(*source_index).CopyAxisCells(payload->range) != payload->cells) {
                    throw std::runtime_error("The cut source changed. Cut or copy the cells again.");
                }
                if (origin == target && payload->sheet == id) {
                    destination.after.ReplaceAxisCells(payload->range, {});
                    destination.edits.emplace_back(payload->range.Cells());
                } else {
                    const auto& source = source_book.At(*source_index);
                    AxisSnapshot removal{source, source, {payload->range.Cells()}};
                    removal.after.ReplaceAxisCells(payload->range, {});
                    changes.push_back({origin, source.Id(), source_book.date1904, std::move(removal)});
                }
            }
            if (parsed || payload->shift_formulas) {
                SheetCells destination_cells;
                for (const auto& [address, cell] : payload->cells) {
                    auto value = cell;
                    const auto offset = range.Position(address);
                    const auto destination_address = range.Offset(address, range.first + offset);
                    if (parsed && SpreadsheetSession::NativeAvailable() &&
                        value.text.size() > 1 && value.text.front() == '=') {
                        value.formula = std::move(value.text);
                    } else if (payload->shift_formulas && !value.formula.empty()) {
                        value.formula = ShiftCopiedFormula(value.formula,
                            range.Offset(address, payload->range.first + offset), destination_address);
                    }
                    destination_cells.emplace(destination_address, std::move(value));
                }
                destination.after.ReplaceCells(bounds, destination_cells);
            } else {
                destination.after.ReplaceAxisCells(range, payload->cells);
            }
            changes.push_back({target, id, book.date1904, std::move(destination)});
            CommitAxisTransaction(std::move(changes));
            if (internal && payload->cut) {
                axis_clipboard_->cut = false;
                ++spreadsheet_clipboard_generation_;
            } else if (!internal && axis_clipboard_) {
                axis_clipboard_.reset();
                ++spreadsheet_clipboard_generation_;
            }
            active_action_ = "Pasted " + AxisLabel(range);
        } catch (const std::exception& error) {
            NotifyWarning(error.what());
        }
        screen_.PostEvent(ftxui::Event::Custom);
    };
    if (supplied) paste(std::move(supplied));
    else if (clipboard && !clipboard->published) paste(std::nullopt);
    else clipboard_controller_.ReadText(paste);
}

void TextltApp::EditSpreadsheetAxis(const std::shared_ptr<DocumentSession>& document, uint64_t id,
    SheetAxisRange range, SheetAxisEdit edit) {
    if (document->read_only || !document->spreadsheet) return;
    if (!CommitSpreadsheetEdits(document.get())) return;
    auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(id);
    if (!index || !book.CanEditAxis(id, range, edit)) {
        NotifyWarning("This row or column edit would affect protected cells, pivot references, or worksheet limits.");
        return;
    }
    try {
        const auto& current = book.At(*index);
        AxisSnapshot change{current, current, {}};
        if (edit == SheetAxisEdit::Replace) {
            change.edits.emplace_back(range.Cells());
            change.after.ReplaceAxisCells(range, {});
        } else {
            change.edits.emplace_back(SheetAxisShift{range, edit});
            change.after.ShiftAxis(range, edit);
        }
        AxisTransaction changes;
        changes.push_back({document, id, book.date1904, std::move(change)});
        CommitAxisTransaction(std::move(changes));
        if (edit != SheetAxisEdit::Replace && axis_clipboard_ && axis_clipboard_->cut &&
            axis_clipboard_->origin.lock() == document && axis_clipboard_->sheet == id) {
            axis_clipboard_->cut = false;
            ++spreadsheet_clipboard_generation_;
        }
        active_action_ = (edit == SheetAxisEdit::Insert ? "Inserted " : edit == SheetAxisEdit::Delete ? "Deleted " : "Cleared ") +
            AxisLabel(range);
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

void TextltApp::OpenCellVisuals(bool spark, bool properties) {
    const auto pane = ActiveSpreadsheet();
    if (!pane) return;
    CloseDropdown();
    const auto document = pane->BoundDocument();
    if (document->read_only) {
        NotifyWarning("This workbook is read-only.");
        return;
    }
    if (!CommitSpreadsheetEdits(document.get())) return;
    try {
        auto& book = *document->spreadsheet;
        book.Synchronize();
        const auto id = pane->ActiveSheetId();
        const auto index = book.FindSheet(id).value();
        const auto range = pane->SelectedRange();
        VisualSpec spec;
        spec.spark = spark;
        spec.type = spark ? 0 : 3;
        spec.range = PivotRangeLabel(range);
        auto list = spark && !properties ? std::vector<VisualSpec>{} : ListVisuals(book, index, spark);
        if (properties) {
            const auto address = PivotAddress(pane->SelectedAddress());
            const auto match = std::find_if(list.begin(), list.end(), [&](const auto& item) {
                return item.destination == address;
            });
            if (match == list.end() || match->multiple) {
                NotifyWarning("Select a cell containing an ungrouped sparkline.");
                return;
            }
            spec = *match;
        } else if (spark && range.Last().column + 1 < Sheet::kMaxColumns) {
            spec.destination = PivotAddress({range.First().row, range.Last().column + 1});
        }
        visual_modal_.Open(spec, std::move(list), [this, document, id](VisualChange change) {
            AxisTransaction transaction;
            transaction.push_back({document, id, document->spreadsheet->date1904, std::move(change)});
            CommitAxisTransaction(std::move(transaction));
            screen_.PostEvent(ftxui::Event::Custom);
        });
        SetActiveLayer(UiLayer::CellVisuals);
    } catch (const std::exception& e) {
        NotifyWarning(e.what());
    }
}

void TextltApp::OpenSheetTable(bool filter) {
    const auto pane = ActiveSpreadsheet();
    if (!pane) return;
    CloseDropdown();
    const auto document = pane->BoundDocument();
    if (document->read_only) return NotifyWarning("This workbook is read-only.");
    if (!CommitSpreadsheetEdits(document.get())) return;
    const auto id = pane->ActiveSheetId();
    auto& book = *document->spreadsheet;
    try {
        book.Synchronize();
        auto edit = ReadTableEdit(book, book.FindSheet(id).value(), pane->SelectedRange(), pane->SelectedAddress(), filter);
        SetActiveLayer(UiLayer::SheetTable);
        sheet_table_modal_.Open(pane->SelectedCellBox(), std::move(edit), [this, document, id](const TableEdit& request) {
            auto& session = *document->spreadsheet;
            auto change = ApplyTableEdit(session, session.FindSheet(id).value(), request);
            RememberSpreadsheetEdit({{document, id, session.date1904, std::move(change)}});
            screen_.PostEvent(ftxui::Event::Custom);
        });
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

void TextltApp::SortSpreadsheet(std::optional<bool> descending) {
    const auto pane = ActiveSpreadsheet();
    if (!pane) return;
    CloseDropdown();
    const auto document = pane->BoundDocument();
    if (document->read_only) {
        NotifyWarning("This workbook is read-only.");
        return;
    }
    if (pane->AxisSelection()) {
        NotifyWarning("Select the cells you want to sort in the worksheet grid.");
        return;
    }
    auto range = pane->SelectedRange();
    if (!CommitSpreadsheetEdits(document.get())) return;
    const uint64_t id = pane->ActiveSheetId();
    try {
        auto& book = *document->spreadsheet;
        if (const auto target = TableSortTarget(book, book.FindSheet(id).value(), range))
            range = target->range;
        else if (range.IsSingleCell()) return NotifyWarning("Select the full range of cells you want to sort.");
    } catch (const std::exception& error) {
        return NotifyWarning(error.what());
    }
    const SheetSortKey key{pane->SelectedAddress().column, descending.value_or(false)};
    if (!descending.has_value()) {
        SetActiveLayer(UiLayer::SheetSort);
        sheet_sort_modal_.Open(range, key, [this, target = std::weak_ptr<DocumentSession>(document), id, range]
            (const SheetSortOptions& options) {
                const auto document = target.lock();
                const auto pane = ActiveSpreadsheet();
                if (!document || !pane || !pane->Edits(document.get()) || pane->ActiveSheetId() != id) {
                    throw std::runtime_error("The selected worksheet is unavailable.");
                }
                ApplySpreadsheetSort(document, id, range, options);
            });
        return;
    }
    try {
        ApplySpreadsheetSort(document, id, range, {SheetAxis::Row, false, false, {key}});
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

void TextltApp::ApplySpreadsheetSort(const std::shared_ptr<DocumentSession>& document, uint64_t id,
    const CellRange& range, const SheetSortOptions& options) {
    if (document->read_only || !document->spreadsheet) throw std::runtime_error("The workbook is unavailable or read-only.");
    auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(id);
    if (!index) throw std::runtime_error("The selected worksheet is unavailable.");
    if (auto target = TableSortTarget(book, *index, range)) {
        if (options.records != SheetAxis::Row || options.keys.empty())
            throw std::invalid_argument("Choose a column to sort complete table rows.");
        target->sort = options;
        target->column = options.keys.front().field;
        auto change = ApplyTableEdit(book, *index, *target);
        RememberSpreadsheetEdit({{document, id, book.date1904, std::move(change)}});
        screen_.PostEvent(ftxui::Event::Custom);
        return;
    }
    const SheetAxisRange records{options.records, 0};
    const size_t start = records.Position(range.First()) + options.has_headers;
    if (start >= records.Position(range.Last())) {
        throw std::invalid_argument("Select at least two rows or columns of data to sort.");
    }
    const CellRange data(records.Offset(range.First(), start), range.Last());
    if (!book.CanReplaceCells(id, data) || book.HasFormula(id, data)) {
        throw std::runtime_error("The sort range includes locked or merged cells, formulas, or pivot output.");
    }
    if (auto order = book.At(*index).GetSortOrder(data, options, book.date1904)) {
        AxisTransaction transaction;
        transaction.push_back({document, id, book.date1904, std::move(*order)});
        CommitAxisTransaction(std::move(transaction));
        active_action_ = "Sorted " + PivotRangeLabel(data);
    } else {
        active_action_ = "Range is already sorted";
    }
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::CloseSpreadsheetSort() {
    sheet_sort_modal_.Close();
    FocusEditor();
}

bool TextltApp::RenameSpreadsheetSheet(DocumentSession& document, uint64_t sheet, const std::string& name) {
    std::vector<std::string*> formulas;
    const auto collect = [&](Cell& cell) {
        if (!cell.formula.empty()) formulas.push_back(&cell.formula);
    };
    for (auto* history : {&spreadsheet_undo_, &spreadsheet_redo_}) {
        for (auto& entry : *history) {
            for (auto& change : entry.changes) {
                if (change.document.lock().get() != &document) continue;
                if (auto* cell = std::get_if<CellChange>(&change.operation)) {
                    collect(cell->before);
                    collect(cell->after);
                } else if (auto* snapshot = std::get_if<AxisSnapshot>(&change.operation)) {
                    snapshot->before.CollectFormulaText(formulas);
                    snapshot->after.CollectFormulaText(formulas);
                    for (auto* references : {&snapshot->formulas_before, &snapshot->formulas_after}) {
                        for (auto& [sheet_id, cells] : *references) {
                            for (auto& [address, cell] : cells) collect(cell);
                        }
                    }
                }
            }
        }
    }
    return document.spreadsheet->RenameSheet(sheet, name, formulas);
}

void TextltApp::RememberSpreadsheetEdit(AxisTransaction transaction) {
    spreadsheet_undo_.push_back({std::move(transaction), next_spreadsheet_edit_id_++});
    UpdateSpreadsheetSaveState(spreadsheet_undo_.back(), false);
    for (const auto& entry : spreadsheet_redo_) UpdateSpreadsheetSaveState(entry, true);
    spreadsheet_redo_.clear();
    if (spreadsheet_undo_.size() > kMaxSpreadsheetHistory) {
        UpdateSpreadsheetSaveState(spreadsheet_undo_.front(), true);
        spreadsheet_undo_.erase(spreadsheet_undo_.begin());
    }
}

void TextltApp::UpdateSpreadsheetSaveState(const SpreadsheetHistoryEntry& entry, bool discard) {
    for (const auto& change : entry.changes) {
        const auto document = change.document.lock();
        if (!document || !document->spreadsheet) continue;
        auto& workbook = *document->spreadsheet;
        if (discard) {
            workbook.ForgetHistoryEdit(change.sheet, entry.id);
        } else {
            workbook.ToggleHistoryEdit(change.sheet, entry.id);
            document->is_dirty = workbook.HasUnsavedChanges();
        }
    }
}

void TextltApp::CommitAxisTransaction(AxisTransaction transaction) {
    if (!ApplyAxisTransaction(transaction, false)) {
        throw std::runtime_error("The affected worksheets changed before the edit could be applied.");
    }
    RememberSpreadsheetEdit(std::move(transaction));
}

bool TextltApp::ApplyAxisTransaction(AxisTransaction& transaction, bool undo) {
    struct Pending {
        std::shared_ptr<DocumentSession> document;
        size_t index;
        Sheet replacement;
        std::vector<CellRange> affected;
        std::optional<SheetAxisShift> shift;
        AxisSnapshot* snapshot = nullptr;
    };
    std::vector<Pending> pending;
    pending.reserve(transaction.size());
    for (auto& change : transaction) {
        const auto document = change.document.lock();
        if (!document || document->read_only || !document->spreadsheet) return false;
        auto& book = *document->spreadsheet;
        const auto index = book.FindSheet(change.sheet);
        if (!index || book.date1904 != change.date1904) return false;
        if (auto* table = std::get_if<TableChange>(&change.operation)) {
            if (transaction.size() != 1 || table->revision != book.UntrackedRevision()) return false;
            book.SwapNativeSnapshot(table->snapshot);
            return true;
        }
        if (auto* visual = std::get_if<VisualChange>(&change.operation)) {
            if (transaction.size() != 1) return false;
            ReplayVisual(book, *index, *visual);
            return true;
        }
        if (auto* chart = std::get_if<ChartChange>(&change.operation)) {
            if (transaction.size() != 1) return false;
            ReplayChart(*book.Native().Get(), *index, *chart);
            for (const auto& pane : spreadsheet_panes_)
                if (pane->Edits(document.get()) && pane->ActiveSheetId() == change.sheet)
                    pane->SelectDrawing(chart->expected_present ? chart->id : 0);
            return true;
        }
        auto replacement = book.At(*index);
        if (const auto* order = std::get_if<SheetSortOrder>(&change.operation)) {
            if (!book.CanReplaceCells(change.sheet, order->range) || book.HasFormula(change.sheet, order->range) ||
                !replacement.ApplySortOrder(*order, undo)) return false;
            pending.push_back({document, *index, std::move(replacement), {order->range}});
            continue;
        }
        if (const auto* edit = std::get_if<CellChange>(&change.operation)) {
            const CellRange range(edit->address, edit->address);
            const auto& current = replacement.CellAt(edit->address);
            const auto& expected = undo ? edit->after : edit->before;
            const auto& target = undo ? edit->before : edit->after;
            if (book.HasPivotOutput(change.sheet, range) || !replacement.CanEditCell(edit->address) ||
                !(replacement.ContentAddress(edit->address) == edit->address) ||
                current.formula != expected.formula ||
                (current.formula.empty() && (current.text != expected.text || current.kind != expected.kind))) return false;
            Cell cell = target;
            cell.layout = current.layout;
            cell.format = current.format;
            replacement.LoadCell(edit->address, std::move(cell));
            pending.push_back({document, *index, std::move(replacement), {range}});
            continue;
        }
        auto& snapshots = std::get<AxisSnapshot>(change.operation);
        std::vector<CellRange> affected;
        std::optional<SheetAxisShift> shifted;
        for (const auto& edit : snapshots.edits) {
            if (const auto* rectangle = std::get_if<CellRange>(&edit)) {
                if (!book.CanReplaceCells(change.sheet, *rectangle)) return false;
                affected.push_back(*rectangle);
            } else {
                const auto& shift = std::get<SheetAxisShift>(edit);
                auto guard = shift.edit;
                if (undo) guard = guard == SheetAxisEdit::Insert ? SheetAxisEdit::Delete : SheetAxisEdit::Insert;
                if (!book.CanEditAxis(change.sheet, shift.range, guard)) return false;
                affected.push_back(shift.range.Cells());
                shifted = SheetAxisShift{shift.range, guard};
            }
        }
        const auto& expected = undo ? snapshots.after : snapshots.before;
        const auto& destination = undo ? snapshots.before : snapshots.after;
        if (!replacement.RestoreAxisSnapshot(expected, destination, snapshots.edits)) return false;
        if (shifted && snapshots.captured_references) {
            const auto& formulas = undo ? snapshots.formulas_after : snapshots.formulas_before;
            for (const auto& [id, cells] : formulas) {
                const auto formula_sheet = book.FindSheet(id);
                if (!formula_sheet) return false;
                for (const auto& [address, value] : cells) {
                    if (book.At(*formula_sheet).CellAt(address).formula != value.formula) return false;
                }
            }
        }
        pending.push_back({document, *index, std::move(replacement), std::move(affected), shifted, &snapshots});
    }

    if (std::none_of(pending.begin(), pending.end(), [](const auto& item) { return item.shift.has_value(); })) {
        struct WorkbookChange {
            SpreadsheetSession* book;
            std::vector<std::pair<size_t, Sheet>> originals;
        };
        std::vector<WorkbookChange> books;
        size_t committed = 0;
        try {
            for (auto& item : pending) {
                auto& book = *item.document->spreadsheet;
                auto at = std::find_if(books.begin(), books.end(), [&](const auto& entry) {
                    return entry.book == &book;
                });
                if (at == books.end()) at = books.insert(books.end(), {&book, {}});
                auto& sheet = book.At(item.index);
                item.replacement.cursor = sheet.cursor;
                item.replacement.dirty = true;
                at->originals.emplace_back(item.index, std::move(sheet));
                sheet = std::move(item.replacement);
            }
            for (auto& entry : books) {
                entry.book->Synchronize();
                ++committed;
            }
        } catch (...) {
            for (auto& entry : books) {
                for (auto& [sheet, original] : entry.originals) entry.book->At(sheet) = std::move(original);
            }
            for (size_t i = 0; i < committed; ++i) books[i].book->Synchronize();
            throw;
        }
    }

    for (auto& item : pending) {
        auto& book = *item.document->spreadsheet;
        const auto& sheet = book.At(item.index);
        const auto id = sheet.Id();
        if (item.shift) {
            item.replacement.cursor = sheet.cursor;
            item.replacement.dirty = true;
            auto& snapshot = *item.snapshot;
            const auto range = item.shift->range;
            const auto affected = SheetAxisRange{range.axis, range.first, range.Limit() - range.first}.Cells();
            const auto read_references = [&] {
                std::map<uint64_t, SheetCells> formulas;
                for (size_t index = 0; index < book.SheetCount(); ++index) {
                    const auto& view = book.At(index);
                    for (const auto& [address, cell] : view.Cells()) {
                        if (!cell.formula.empty() && (index != item.index || !affected.Contains(address))) {
                            formulas[view.Id()].emplace(address, cell);
                        }
                    }
                }
                return formulas;
            };
            if (!snapshot.captured_references) snapshot.formulas_before = read_references();
            book.ApplyAxisShift(item.index, *item.shift, std::move(item.replacement), snapshot.captured_references);
            if (!snapshot.captured_references) {
                snapshot.after = book.At(item.index);
                snapshot.formulas_after = read_references();
                for (auto& [sheet_id, cells] : snapshot.formulas_before) {
                    auto& after = snapshot.formulas_after[sheet_id];
                    for (auto cell = cells.begin(); cell != cells.end();) {
                        const auto current = after.find(cell->first);
                        if (current != after.end() && current->second.formula == cell->second.formula) {
                            after.erase(current);
                            cell = cells.erase(cell);
                        } else {
                            ++cell;
                        }
                    }
                }
                snapshot.captured_references = true;
            } else {
                const auto& formulas = undo ? snapshot.formulas_before : snapshot.formulas_after;
                for (const auto& [sheet_id, cells] : formulas) {
                    auto& formula_sheet = book.At(*book.FindSheet(sheet_id));
                    for (const auto& [address, saved] : cells) {
                        auto cell = formula_sheet.CellAt(address);
                        cell.formula = saved.formula;
                        formula_sheet.LoadCell(address, std::move(cell));
                    }
                }
                book.Synchronize();
            }
        }
        for (const auto& range : item.affected) book.MarkPivotSourceChanged(id, range);
        for (const auto& pane : spreadsheet_panes_) {
            if (pane->Edits(item.document.get()) && pane->ActiveSheetId() == id) pane->UpdateAfterAxisEdit();
        }
    }
    return true;
}

void TextltApp::UndoSpreadsheetEdit(bool redo) {
    const auto pane = ActiveSpreadsheet();
    if (!pane) return;
    const auto active = pane->BoundDocument();
    if (active->read_only) return;
    if (!CommitSpreadsheetEdits(active.get())) return;
    auto& from = redo ? spreadsheet_redo_ : spreadsheet_undo_;
    auto& to = redo ? spreadsheet_undo_ : spreadsheet_redo_;
    const auto involves_active = [&](const auto& entry) {
        return std::any_of(entry.changes.begin(), entry.changes.end(), [&](const auto& change) {
            return change.document.lock() == active;
        });
    };
    bool skipped = false;
    try {
        for (;;) {
            const auto match = std::find_if(from.rbegin(), from.rend(), involves_active);
            if (match == from.rend()) break;
            to.push_back(*match);
            bool applied;
            try {
                applied = ApplyAxisTransaction(to.back().changes, !redo);
            } catch (...) {
                to.pop_back();
                throw;
            }
            if (applied) {
                UpdateSpreadsheetSaveState(to.back(), false);
                from.erase(std::prev(match.base()));
                active_action_ = redo ? "Redid spreadsheet edit" : "Undid spreadsheet edit";
                break;
            }
            to.pop_back();
            const auto& change = match->changes.front();
            if (std::holds_alternative<SheetSortOrder>(change.operation) &&
                active->spreadsheet->FindSheet(change.sheet)) {
                NotifyWarning("The sort cannot be replayed because the worksheet layout or protection changed.");
                return;
            }
            UpdateSpreadsheetSaveState(*match, true);
            from.erase(std::prev(match.base()));
            skipped = true;
        }
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
    if (skipped) NotifyWarning("Skipped spreadsheet history that conflicts with worksheet changes.");
}

} // namespace textlt
