#include "app.hpp"

#include <utility>

#include "modals/delete_confirmation_popup.hpp"
#include "path_utils.hpp"

namespace textlt {
namespace {

bool CanFindSelection(const DocumentSession& document) {
    return document.HasSelection() && document.CursorRow() == document.SelectionState().anchor_y;
}

bool HasFilePath(const DocumentSession& document) {
    return !document.IsMemoryOnly() && !document.temporary;
}

} // namespace

bool TextltApp::OpenEditorContextMenu(int x, int y) {
    if (!MainViewCanActivateEditorPane()) return false;

    const size_t pane_count = VisibleEditorPaneCount();
    size_t pane = 0;
    for (; pane < pane_count; ++pane) {
        if (document_pane_kinds_[pane] == 1) {
            const auto& sheet = spreadsheet_panes_[pane];
            const auto tab = sheet->SheetTabAt(x, y);
            const auto header = tab ? std::nullopt : sheet->AxisHeaderAt(x, y);
            if (!tab && !header && !sheet->SelectContextCellAt(x, y)) continue;
            SetActiveEditorPane(pane);
            if (find_panel_focus_) {
                find_panel_focus_ = false;
                find_replace_panel_->SetFocused(false);
            }
            if (tab) {
                OpenSpreadsheetTabContextMenu(x, y, sheet, *tab);
                return true;
            }
            if (header) {
                sheet->SelectAxisHeader(*header, false, true);
                OpenSpreadsheetAxisMenu(x, y, sheet, *sheet->AxisSelection());
                return true;
            }
            using State = SpreadsheetComponent::SelectionState;
            const bool editable = sheet->CanEditSelection();
            const bool range = sheet->HasCellRange();
            const bool has_text = !range && !sheet->SelectedCellText().empty();
            const auto border = [&](const char* command, const char* label, CellSide side) {
                return ContextMenuComponent::Item{command,
                    (sheet->SelectionBorderHidden(side) ? "Show " : "Hide ") + std::string(label),
                    sheet->CanEditSelectionBorder(side)};
            };
            std::vector<ContextMenuComponent::Item> items{
                {"sheet.cut", "Cut", editable && has_text},
                {"sheet.copy", "Copy", has_text},
                {"sheet.paste", "Paste", editable && !range},
                {},
                {"sheet.format_cell", "Format Cell...", editable},
            };
            const auto wrap = sheet->SelectionWrap();
            if (wrap != State::On) items.push_back({"sheet.enable_wrap", "Enable Word Wrap", editable});
            if (wrap != State::Off) items.push_back({"sheet.disable_wrap", "Disable Word Wrap", editable});
            items.insert(items.end(), {
                {},
                border("sheet.toggle_border_top", "Top Border", CellSide::Top),
                border("sheet.toggle_border_bottom", "Bottom Border", CellSide::Bottom),
                border("sheet.toggle_border_left", "Left Border", CellSide::Left),
                border("sheet.toggle_border_right", "Right Border", CellSide::Right),
                {},
            });
            const auto lock = sheet->SelectionLock();
            const bool can_change_lock = sheet->CanChangeSheetLayout();
            if (lock != State::On) {
                items.push_back({"sheet.lock_selection", range ? "Lock Range" : "Lock Cell", can_change_lock});
            }
            if (lock != State::Off) {
                items.push_back({"sheet.unlock_selection", range ? "Unlock Range" : "Unlock Cell", can_change_lock});
            }
            const bool can_unmerge = sheet->CanUnmergeSelection();
            if (range || can_unmerge) {
                items.push_back({});
                items.push_back({"sheet.merge_cells", "Merge Cells", sheet->CanMergeSelection()});
                items.push_back({"sheet.unmerge_cells", "Unmerge Cells", can_unmerge});
            }
            if (!range && IsValidCellFillAlphabet(sheet->SelectedCellText())) {
                items.push_back({});
                items.push_back({"sheet.use_fill_alphabet", "Use Cell as Fill Alphabet"});
            }
            editor_context_menu_.Open(x, y, std::move(items));
            return true;
        }
        const auto* viewport = document_workspace_.PaneViewport(pane);
        if (viewport && viewport->Box().Contain(x, y)) break;
    }
    if (pane == pane_count) return false;

    if (pane != document_workspace_.ActiveEditorPaneIndex()) SetActiveEditorPane(pane);
    else FocusEditor();
    if (find_panel_focus_) {
        find_panel_focus_ = false;
        find_replace_panel_->SetFocused(false);
    }

    const auto editor = ActiveEditor();
    const auto document = editor ? editor->GetSession() : nullptr;
    if (!document) return false;
    const bool selection = document->HasSelection();
    const bool editable = !document->read_only;
    const bool has_text = document->lines.size() > 1 ||
        (!document->lines.empty() && !document->lines.front().empty());
    const auto item = [this](const char* id, bool enabled) {
        const auto* command = command_registry_.Find(id);
        return ContextMenuComponent::Item{id, command ? command->title : id,
            enabled && command_registry_.Enabled(id)};
    };
    editor_context_menu_.Open(x, y, {
        item("edit.undo", editable && document->history.CanUndo()),
        item("edit.redo", editable && document->history.CanRedo()),
        {},
        item("edit.cut", editable && selection),
        item("edit.copy", selection),
        item("edit.paste", editable),
        item("edit.select_all", has_text),
        {},
        item("edit.toggle_case", editable && selection),
        item("edit.uppercase", editable && selection),
        item("edit.lowercase", editable && selection),
        {},
        item("edit.indent_right", editable),
        item("edit.indent_left", document->CanOutdentLines()),
        {},
        item("edit.find_selection", CanFindSelection(*document)),
        item("file.copy_path", HasFilePath(*document)),
    });
    return true;
}

void TextltApp::OpenSpreadsheetTabContextMenu(int x, int y,
    const std::shared_ptr<SpreadsheetComponent>& pane, size_t index) {
    const auto document = ActiveSessionPtr();
    const auto& workbook = *document->spreadsheet;
    const bool editable = !document->read_only;
    const bool different_dates = copied_sheet_ && copied_sheet_->date1904 != workbook.date1904;
    editor_context_menu_.Open(x, y, {
        {"copy", "Copy Sheet"},
        {"paste", different_dates ? "Paste Sheet (different date system)" : "Paste Sheet After",
            editable && copied_sheet_.has_value() && !different_dates && workbook.CanInsertSheetAt(index + 1)},
        {"insert", "Insert Sheet Before", editable && workbook.CanInsertSheetAt(index)},
        {},
        {"left", "Move Sheet Left", editable && index > 0 && workbook.CanMoveSheet(index, index - 1)},
        {"right", "Move Sheet Right", editable && workbook.CanMoveSheet(index, index + 1)},
        {},
        {"delete", "Delete Sheet...", editable && workbook.CanDeleteSheet(index)},
    }, [this, pane, target = std::weak_ptr<DocumentSession>(document), sheet_id = workbook.At(index).Id()]
        (const std::string& command) {
        const auto document = target.lock();
        if (!document || !document->spreadsheet || !pane->Edits(document.get())) return;
        auto& workbook = *document->spreadsheet;
        const auto index = workbook.FindSheet(sheet_id);
        if (!index) return;
        CommitSpreadsheetEdits(document.get());
        if (command == "copy") {
            copied_sheet_ = CopiedSheet{workbook.At(*index), workbook.date1904};
            return;
        }
        if (document->read_only) return;

        const auto refresh = [this](const std::shared_ptr<DocumentSession>& document) {
            try {
                document->spreadsheet->Synchronize();
            } catch (const std::exception& failure) {
                NotifyWarning(failure.what());
                return false;
            }
            document->is_dirty = true;
            for (const auto& pane : spreadsheet_panes_) {
                if (pane->Edits(document.get())) pane->Bind(document);
            }
            return true;
        };
        if (command == "delete") {
            if (!workbook.CanDeleteSheet(*index)) return;
            ConfirmSpreadsheetChange("Delete Sheet", "Delete \"" + workbook.At(*index).name +
                "\" and all its cells?", "Delete", [this, target, sheet_id, refresh] {
                const auto document = target.lock();
                if (!document || document->read_only || !document->spreadsheet) return;
                auto& workbook = *document->spreadsheet;
                const auto index = workbook.FindSheet(sheet_id);
                if (!index) return;
                CommitSpreadsheetEdits(document.get());
                if (workbook.DeleteSheet(*index)) refresh(document);
            });
            return;
        }

        std::optional<size_t> inserted;
        if (command == "insert" && workbook.CanInsertSheetAt(*index)) {
            inserted = workbook.InsertSheet(*index);
        } else if (command == "paste" && copied_sheet_ && copied_sheet_->date1904 == workbook.date1904 &&
            workbook.CanInsertSheetAt(*index + 1)) {
            inserted = workbook.InsertSheet(*index + 1, copied_sheet_->sheet);
        } else if (command == "left" && *index > 0 && workbook.CanMoveSheet(*index, *index - 1)) {
            workbook.MoveSheet(*index, *index - 1);
        } else if (command == "right" && workbook.CanMoveSheet(*index, *index + 1)) {
            workbook.MoveSheet(*index, *index + 1);
        } else {
            return;
        }
        if (refresh(document) && inserted) pane->SelectSheet(*inserted);
    });
}

void TextltApp::OpenSpreadsheetCellFormat() {
    const auto sheet = ActiveSpreadsheet();
    const auto document = ActiveSessionPtr();
    if (!sheet || !document || !sheet->CanEditSelection()) return;
    CommitSpreadsheetEdits(document.get());
    SetActiveLayer(UiLayer::SpreadsheetCellFormat);
    spreadsheet_cell_format_.Open(sheet->SelectedCellFormat(), sheet->AddressLabel());
}

void TextltApp::CloseSpreadsheetCellFormat() {
    spreadsheet_cell_format_.Close();
    FocusEditor();
}

void TextltApp::MergeSpreadsheetCells() {
    const auto sheet = ActiveSpreadsheet();
    if (!sheet || !sheet->CanMergeSelection()) return;
    sheet->CommitEdit();
    auto merge = sheet->MergeSelectionTarget();
    if (sheet->MergeWouldDiscardValues()) {
        ConfirmSpreadsheetChange("Merge Cells",
            "Merging keeps the upper-left cell's value and clears the other selected values.", "Merge",
            [merge = std::move(merge)] { merge(true); });
    } else {
        merge(false);
    }
}

void TextltApp::PresentSpreadsheetFill(SpreadsheetComponent::FillRequest request) {
    if (!request.error.empty()) {
        NotifyWarning(request.error);
        return;
    }
    const auto run = [this, count = request.overwrite_count](std::function<bool()> apply) {
        const auto commit = [this, apply = std::move(apply)] {
            if (!apply()) NotifyWarning("The sheet changed before Fill Series could apply. Start the fill again.");
        };
        if (count) {
            ConfirmSpreadsheetChange("Fill Series", "Replace " + std::to_string(count) +
                (count == 1 ? " existing cell value?" : " existing cell values?"), "Fill", commit);
        } else {
            commit();
        }
    };
    if (request.choices.size() == 1) {
        run(std::move(request.choices.front().apply));
        return;
    }
    std::vector<ContextMenuComponent::Item> items;
    for (size_t i = 0; i < request.choices.size(); ++i) {
        items.push_back({std::to_string(i), std::move(request.choices[i].label)});
    }
    editor_context_menu_.Open(request.x, request.y, std::move(items),
        [choices = std::move(request.choices), run](const std::string& command) {
            run(choices.at(std::stoul(command)).apply);
        });
}

void TextltApp::UseSelectedCellAsFillAlphabet() {
    const auto sheet = ActiveSpreadsheet();
    if (!sheet || sheet->HasCellRange()) return;
    sheet->CommitEdit();
    const auto alphabet = sheet->SelectedCellText();
    if (!IsValidCellFillAlphabet(alphabet)) {
        NotifyWarning("Use a cell containing 2 to 128 distinct characters in the desired order, with no spaces.");
        return;
    }
    for (const auto& pane : spreadsheet_panes_) pane->SetFillAlphabet(alphabet);
    NotifySuccess("Custom fill alphabet set.");
}

void TextltApp::ConfirmSpreadsheetChange(std::string title, std::string message, std::string label,
    std::function<void()> apply) {
    pending_spreadsheet_change_ = std::move(apply);
    spreadsheet_confirmation_title_ = std::move(title);
    spreadsheet_confirmation_message_ = std::move(message);
    spreadsheet_confirmation_label_ = std::move(label);
    spreadsheet_confirm_focused_ = false;
    SetActiveLayer(UiLayer::SpreadsheetConfirmation);
}

ftxui::Element TextltApp::RenderSpreadsheetConfirmation() {
    return RenderConfirmationPopup(current_theme_, spreadsheet_confirmation_title_, spreadsheet_confirmation_message_,
        spreadsheet_confirmation_label_, spreadsheet_cancel_box_, spreadsheet_confirm_box_,
        !spreadsheet_confirm_focused_, spreadsheet_confirm_focused_);
}

bool TextltApp::HandleSpreadsheetConfirmationEvent(ftxui::Event event) {
    using namespace ftxui;
    if (event == Event::Custom) return false;
    if (event == Event::Tab || event == Event::TabReverse) {
        spreadsheet_confirm_focused_ = !spreadsheet_confirm_focused_;
        return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowRight) {
        spreadsheet_confirm_focused_ = event == Event::ArrowRight;
        return true;
    }
    const bool click = event.is_mouse() && event.mouse().button == Mouse::Left &&
        event.mouse().motion == Mouse::Pressed;
    const bool confirm = (event == Event::Return && spreadsheet_confirm_focused_) ||
        (click && spreadsheet_confirm_box_.Contain(event.mouse().x, event.mouse().y));
    const bool cancel = event == Event::Escape || (event == Event::Return && !confirm) || (click &&
        spreadsheet_cancel_box_.Contain(event.mouse().x, event.mouse().y));
    if (confirm || cancel) {
        auto apply = std::exchange(pending_spreadsheet_change_, {});
        if (confirm && apply) apply();
        FocusEditor();
    }
    return true;
}

void TextltApp::CopySpreadsheetCell(bool cut) {
    const auto sheet = ActiveSpreadsheet();
    const auto document = ActiveSessionPtr();
    if (!sheet || !document) return;
    if (const auto headers = sheet->AxisSelection()) {
        CopySpreadsheetAxis(document, sheet->ActiveSheetId(), *headers, cut);
        return;
    }
    if (sheet->HasCellRange() || (cut && !sheet->CanEditSelection())) return;
    CommitSpreadsheetEdits(document.get());
    if (!clipboard_controller_.WriteText(sheet->SelectedCellText())) {
        NotifyError(ClipboardController::kWriteFailed);
        return;
    }
    axis_clipboard_.reset();
    ++axis_clipboard_generation_;
    if (cut) sheet->ClearSelectedCell();
}

void TextltApp::PasteSpreadsheetCell() {
    const auto sheet = ActiveSpreadsheet();
    const auto document = ActiveSessionPtr();
    if (!sheet || !document) return;
    if (const auto headers = sheet->AxisSelection()) {
        PasteSpreadsheetAxis(document, sheet->ActiveSheetId(), *headers);
        return;
    }
    if (sheet->HasCellRange() || !sheet->CanEditSelection()) return;
    CommitSpreadsheetEdits(document.get());
    clipboard_controller_.ReadText([this, paste = sheet->CellPasteTarget()](std::optional<std::string> text) {
        if (text && !text->empty()) {
            paste(std::move(*text));
        } else {
            active_action_ = text ? "Clipboard has no text." : "Could not read the clipboard.";
        }
        screen_.PostEvent(ftxui::Event::Custom);
    });
}

void TextltApp::CommandEditChangeCase(transform::CaseMode mode) {
    const auto editor = ActiveEditor();
    if (!editor || editor->IsReadOnly()) return;
    FocusEditor();
    if (editor->ChangeCase(mode)) {
        switch (mode) {
            case transform::CaseMode::Toggle: active_action_ = "Toggled case"; break;
            case transform::CaseMode::Upper: active_action_ = "Converted to uppercase"; break;
            case transform::CaseMode::Lower: active_action_ = "Converted to lowercase"; break;
        }
    }
    CloseDropdown();
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::CommandEditorIndentRight() {
    const auto editor = ActiveEditor();
    if (!editor || editor->IsReadOnly()) return;
    FocusEditor();
    if (editor->IndentLines()) active_action_ = "Indented lines";
}

void TextltApp::CommandFindSelection() {
    const auto editor = ActiveEditor();
    const auto document = editor ? editor->GetSession() : nullptr;
    if (document && CanFindSelection(*document)) {
        OpenFindPanel(false, editor->GetSelectedText());
    }
}

void TextltApp::CommandCopyFilePath() {
    const auto document = ActiveSessionPtr();
    if (!document || !HasFilePath(*document)) {
        NotifyWarning("No file path to copy.");
        return;
    }

    std::error_code error;
    const auto path = std::filesystem::absolute(document->path, error);
    active_action_ = !error && clipboard_controller_.WriteText(Utf8FromPath(path))
        ? "Copied file path to clipboard" : "Could not copy file path to the system clipboard";
    if (active_action_ == "Copied file path to clipboard") NotifySuccess("Path copied.");
    else NotifyError("Could not copy path.");
}

} // namespace textlt
