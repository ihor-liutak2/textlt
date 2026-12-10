#include "find_replace/find_replace_panel.hpp"

#include "editor/clipboard_controller.hpp"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <utility>

#include "editor_utils.hpp"
#include "ftxui/component/mouse.hpp"
#include "keyboard_shortcuts.hpp"

namespace textlt {
namespace {

constexpr int kPanelWidth = 28;
constexpr int kPanelInnerWidth = kPanelWidth;
constexpr int kFieldColumns = kPanelInnerWidth - 2;
constexpr int kResultPreviewColumns = kPanelInnerWidth - 2;
constexpr int kResultRowHeight = 2;
constexpr int kDoubleClickMs = 500;

bool IsPrimaryPress(ftxui::Event event) {
    return event.is_mouse() &&
        event.mouse().button == ftxui::Mouse::Left &&
        event.mouse().motion == ftxui::Mouse::Pressed;
}

bool ContainsPoint(const ftxui::Box& box, int x, int y) {
    return box.x_min <= box.x_max && box.y_min <= box.y_max && box.Contain(x, y);
}

constexpr ftxui::Box kNoHitbox{0, -1, 0, -1};

bool IsWheel(ftxui::Event event) {
    return event.is_mouse() &&
        (event.mouse().button == ftxui::Mouse::WheelUp ||
         event.mouse().button == ftxui::Mouse::WheelDown);
}

bool IsBackspace(const ftxui::Event& event) {
    return event == ftxui::Event::Backspace || event.input() == "\x7f" ||
        event.input() == "\x08";
}

bool IsDelete(const ftxui::Event& event) {
    return event == ftxui::Event::Delete || event.input() == "\x1B[3~";
}

std::string WindowedText(const std::string& value, std::size_t cursor,
    std::size_t columns, std::size_t& shown_cursor) {
    cursor = std::min(cursor, value.size());
    const std::size_t cursor_column =
        utils::Utf8DisplayWidth(value, 0, cursor);
    const std::size_t start_column =
        cursor_column > columns ? cursor_column - columns : 0;
    const std::size_t start = utils::Utf8ByteIndexAtDisplayColumn(
        value, 0, start_column);
    const std::size_t end = utils::Utf8ByteIndexAtDisplayColumn(
        value, start, columns + 1);
    shown_cursor = cursor >= start ? std::min(cursor - start, end - start) : 0;
    return value.substr(start, end - start);
}

// Shortens a match preview around the match, keeping highlight offsets aligned.
std::string TrimPreview(const std::string& preview, std::size_t match_start,
    std::size_t match_length, std::size_t columns, std::size_t& shown_start,
    std::size_t& shown_length) {
    match_start = std::min(match_start, preview.size());
    match_length = std::min(match_length, preview.size() - match_start);
    const std::size_t match_column =
        utils::Utf8DisplayWidth(preview, 0, match_start);
    const std::size_t match_width =
        utils::Utf8DisplayWidth(preview, match_start, match_start + match_length);
    const std::size_t left_budget = columns > match_width
        ? (columns - match_width) / 3 : 0;
    const std::size_t start_column =
        match_column > left_budget ? match_column - left_budget : 0;
    const std::size_t start = utils::Utf8ByteIndexAtDisplayColumn(
        preview, 0, start_column);
    const std::size_t end = utils::Utf8ByteIndexAtDisplayColumn(
        preview, start, columns);
    const std::string shown = preview.substr(start, end - start);
    shown_start = match_start >= start ? match_start - start : 0;
    if (shown_start > shown.size()) shown_start = shown.size();
    shown_length = std::min(shown.size() - shown_start, match_length);
    return shown;
}

ftxui::Element HighlightedPreview(const Theme& theme, const std::string& preview,
    std::size_t match_start, std::size_t match_length, bool active,
    const ftxui::Color& base_color) {
    using namespace ftxui;
    std::size_t shown_start = 0;
    std::size_t shown_length = 0;
    const std::string shown = TrimPreview(preview, match_start, match_length,
        kResultPreviewColumns - 1, shown_start, shown_length);
    if (shown_length == 0 || shown_start > shown.size()) {
        return text(shown) | color(base_color);
    }
    Elements parts;
    if (shown_start > 0) {
        parts.push_back(text(shown.substr(0, shown_start)) | color(base_color));
    }
    parts.push_back(text(shown.substr(shown_start, shown_length)) |
        bgcolor(active ? theme.active_match_bg : theme.match_bg) |
        color(theme.selection_fg));
    const std::size_t after = shown_start + shown_length;
    if (after < shown.size()) {
        parts.push_back(text(shown.substr(after)) | color(base_color));
    }
    return hbox(std::move(parts));
}

ftxui::Element FieldElement(const Theme& theme, const std::string& value,
    std::size_t cursor, bool focused, bool select_all, const char* placeholder) {
    using namespace ftxui;
    const ftxui::Color border = focused ? theme.modal_accent : theme.gutter;
    if (value.empty() && !focused) {
        return text(std::string(" ") + placeholder) | color(theme.gutter) |
            borderStyled(LIGHT, border);
    }
    if (select_all) {
        return text(" " + value) | bgcolor(theme.selection_bg) |
            color(theme.selection_fg) | borderStyled(LIGHT, border);
    }
    std::size_t shown_cursor = 0;
    const std::string shown = WindowedText(value, cursor, kFieldColumns, shown_cursor);
    Elements parts;
    if (shown_cursor > 0) {
        parts.push_back(text(" " + shown.substr(0, shown_cursor)));
    } else {
        parts.push_back(text(" "));
    }
    if (focused) {
        const std::size_t glyph_end =
            utils::NextUtf8CodepointStart(shown, shown_cursor);
        parts.push_back(text(shown_cursor < shown.size()
                ? shown.substr(shown_cursor, glyph_end - shown_cursor) : " ")
            | inverted);
        if (shown_cursor < shown.size()) {
            parts.push_back(text(shown.substr(glyph_end)));
        }
    } else {
        parts.push_back(text(shown.substr(shown_cursor)));
    }
    return hbox(std::move(parts)) | borderStyled(LIGHT, border);
}

} // namespace

FindReplacePanel::FindReplacePanel(const Theme* theme, StatusCallback status,
    RedrawCallback redraw, CloseCallback close)
    : theme_(theme), status_(std::move(status)), redraw_(std::move(redraw)),
      close_(std::move(close)) {}

void FindReplacePanel::SetTarget(FindTarget* target) {
    if (target_ == target) return;
    if (open_ && target_) target_->ClearHighlights();
    target_ = target;
    if (target_ && !target_->OffersReplaceMode()) tab_ = FindReplaceTab::Find;
    have_snapshot_ = false;
    activated_ = false;
    if (open_) Refresh();
}

void FindReplacePanel::Open(FindReplaceTab tab, std::optional<std::string> query) {
    if (query) {
        query_ = std::move(*query);
        query_cursor_ = query_.size();
        query_select_all_ = false;
        selected_ = 0;
        result_scroll_ = 0;
    }
    open_ = true;
    focused_ = true;
    tab_ = target_ && !target_->OffersReplaceMode() ? FindReplaceTab::Find : tab;
    focus_ = Field::Query;
    have_snapshot_ = false;
    activated_ = false;
    Refresh();
}

void FindReplacePanel::Close() {
    if (!open_) return;
    open_ = false;
    focused_ = false;
    if (target_) target_->ClearHighlights();
    results_.clear();
    total_matches_ = 0;
    confirming_replace_all_ = false;
    selected_ = 0;
    result_scroll_ = 0;
    activated_ = false;
}

void FindReplacePanel::SetFocused(bool focused) {
    focused_ = focused;
    if (focused) {
        if (focus_ == Field::Results && results_.empty()) focus_ = Field::Query;
    }
}

bool FindReplacePanel::Contains(int x, int y) const {
    return ContainsPoint(panel_box_, x, y);
}

void FindReplacePanel::Refresh() {
    CancelReplaceAll();
    feedback_.clear();
    const std::size_t previous_selection = selected_;
    results_.clear();
    total_matches_ = 0;
    selected_ = 0;
    result_scroll_ = 0;
    activated_ = false;
    if (!target_) return;
    known_available_ = target_->IsAvailable();
    known_version_ = target_->Version();
    have_snapshot_ = true;
    if (!known_available_) {
        target_->ClearHighlights();
        return;
    }
    if (query_.empty()) {
        target_->ClearHighlights();
        return;
    }
    results_ = target_->Find(query_, options_, kFindResultLimit, total_matches_);
    if (results_.empty()) {
        selected_ = 0;
        return;
    }
    selected_ = std::min(previous_selection, results_.size() - 1);
    EnsureSelectedVisible();
}

void FindReplacePanel::Tick() {
    if (!open_ || !target_) return;
    if (!HasCurrentSnapshot()) Refresh();
}

bool FindReplacePanel::HasCurrentSnapshot() const {
    return have_snapshot_ && target_ && target_->IsAvailable() == known_available_ &&
        target_->Version() == known_version_;
}

void FindReplacePanel::Report(const std::string& message) {
    feedback_ = message;
    if (status_) status_(message);
    RequestRedraw();
}

void FindReplacePanel::RequestRedraw() {
    if (redraw_) redraw_();
}

std::vector<FindReplacePanel::Field> FindReplacePanel::FocusOrder() const {
    std::vector<Field> order = {
        Field::ToggleReplace,
        Field::Close,
        Field::Query,
        Field::MatchCase,
        Field::WholeWord,
        Field::Clear,
        Field::Previous,
        Field::Next,
    };
    if (tab_ == FindReplaceTab::Replace) {
        order.push_back(Field::ReplaceInput);
        order.push_back(Field::Replace);
        order.push_back(Field::ReplaceAll);
        order.push_back(Field::CancelReplaceAll);
        order.push_back(Field::ConfirmReplaceAll);
    }
    order.push_back(Field::Results);
    order.erase(std::remove_if(order.begin(), order.end(),
        [this](Field field) { return !IsEnabled(field); }), order.end());
    return order;
}

bool FindReplacePanel::IsEnabled(Field field) const {
    switch (field) {
        case Field::ToggleReplace: return !target_ || target_->OffersReplaceMode();
        case Field::Clear: return !query_.empty();
        case Field::Previous:
        case Field::Next:
        case Field::Results: return !results_.empty();
        case Field::ReplaceInput:
            return tab_ == FindReplaceTab::Replace && target_ && target_->SupportsReplace();
        case Field::Replace:
        case Field::ReplaceAll:
            return IsEnabled(Field::ReplaceInput) && !results_.empty() &&
                !confirming_replace_all_;
        case Field::ConfirmReplaceAll:
        case Field::CancelReplaceAll:
            return tab_ == FindReplaceTab::Replace && confirming_replace_all_;
        default: return true;
    }
}

void FindReplacePanel::CycleFocus(int direction) {
    const std::vector<Field> order = FocusOrder();
    if (order.empty()) return;
    const auto found = std::find(order.begin(), order.end(), focus_);
    int index = found == order.end() ? (direction > 0 ? -1 : 0)
        : static_cast<int>(found - order.begin());
    index = (index + direction + static_cast<int>(order.size())) %
        static_cast<int>(order.size());
    FocusField(order[static_cast<std::size_t>(index)]);
}

void FindReplacePanel::FocusField(Field field) {
    if (IsEnabled(field)) focus_ = field;
}

void FindReplacePanel::OnQueryChanged() {
    query_cursor_ = std::min(query_cursor_, query_.size());
    Refresh();
    if (results_.empty()) {
        RequestRedraw();
    } else {
        ActivateSelected();
    }
}

void FindReplacePanel::OnReplacementChanged() {
    CancelReplaceAll();
    feedback_.clear();
    replacement_cursor_ = std::min(replacement_cursor_, replacement_.size());
    RequestRedraw();
}

void FindReplacePanel::EnsureSelectedVisible() {
    UpdateResultViewport();
    if (results_.empty()) {
        selected_ = 0;
        result_scroll_ = 0;
        return;
    }
    selected_ = std::min(selected_, results_.size() - 1);
    const std::size_t page = std::max<std::size_t>(1, result_visible_rows_);
    if (selected_ < result_scroll_) {
        result_scroll_ = selected_;
    } else if (selected_ >= result_scroll_ + page) {
        result_scroll_ = selected_ + 1 - page;
    }
    const std::size_t max_scroll =
        results_.size() > page ? results_.size() - page : 0;
    result_scroll_ = std::min(result_scroll_, max_scroll);
}

void FindReplacePanel::UpdateResultViewport() {
    const int height = results_view_box_.y_max - results_view_box_.y_min + 1;
    if (height > 0) {
        result_visible_rows_ = static_cast<std::size_t>(std::max(1, height / kResultRowHeight));
    }
    const auto max_scroll = results_.size() > result_visible_rows_
        ? results_.size() - result_visible_rows_ : 0;
    result_scroll_ = std::min(result_scroll_, max_scroll);
}

void FindReplacePanel::ActivateSelected() {
    if (!target_ || !target_->IsAvailable() || results_.empty()) return;
    selected_ = std::min(selected_, results_.size() - 1);
    target_->Activate(selected_);
    activated_ = true;
    EnsureSelectedVisible();
    RequestRedraw();
}

void FindReplacePanel::MoveSelection(int delta, bool activate) {
    if (results_.empty()) return;
    int next = static_cast<int>(selected_) + delta;
    if (!activated_ && delta > 0) next = static_cast<int>(selected_);
    const int count = static_cast<int>(results_.size());
    next = (next % count + count) % count;
    selected_ = static_cast<std::size_t>(next);
    EnsureSelectedVisible();
    if (activate) ActivateSelected();
    RequestRedraw();
}

void FindReplacePanel::ClearQuery() {
    query_.clear();
    query_cursor_ = 0;
    query_select_all_ = false;
    Refresh();
    focus_ = Field::Query;
    RequestRedraw();
}

void FindReplacePanel::ToggleMatchCase() {
    options_.match_case = !options_.match_case;
    Refresh();
    RequestRedraw();
}

void FindReplacePanel::ToggleWholeWord() {
    options_.whole_word = !options_.whole_word;
    Refresh();
    RequestRedraw();
}

void FindReplacePanel::ReplaceSelected() {
    if (!IsEnabled(Field::Replace)) return;
    if (!HasCurrentSnapshot()) {
        Refresh();
        Report("Search changed. Review the matches again.");
        return;
    }
    const std::size_t index = std::min(selected_, results_.size() - 1);
    std::string error;
    if (!target_->ReplaceAt(index, replacement_, error)) {
        Refresh();
        Report(error.empty() ? "Could not replace match" : error);
        return;
    }
    Refresh();
    activated_ = false;
    Report("Replaced 1 match");
}

void FindReplacePanel::BeginReplaceAll() {
    if (!IsEnabled(Field::ReplaceAll)) return;
    if (!HasCurrentSnapshot()) {
        Refresh();
        Report("Search changed. Review the matches again.");
        return;
    }
    confirming_replace_all_ = true;
    feedback_.clear();
    focus_ = Field::CancelReplaceAll;
    RequestRedraw();
}

void FindReplacePanel::ConfirmReplaceAll() {
    if (!IsEnabled(Field::ConfirmReplaceAll)) return;
    CancelReplaceAll();
    if (!HasCurrentSnapshot() || !IsEnabled(Field::ReplaceAll)) {
        Refresh();
        Report("Search changed. Review the matches again.");
        return;
    }
    const std::size_t count = total_matches_;
    std::string error;
    if (!target_->ReplaceAll(replacement_, count, error)) {
        Refresh();
        Report(error.empty() ? "Could not replace matches" : error);
        return;
    }
    Refresh();
    Report("Replaced " + std::to_string(count) + (count == 1 ? " match" : " matches"));
}

void FindReplacePanel::CancelReplaceAll() {
    if (!confirming_replace_all_) return;
    confirming_replace_all_ = false;
    if (focus_ == Field::ConfirmReplaceAll || focus_ == Field::CancelReplaceAll) {
        focus_ = Field::ReplaceAll;
    }
}

bool FindReplacePanel::HandleFieldKey(ftxui::Event event, std::string& value,
    std::size_t& cursor, bool& select_all, bool query_field) {
    cursor = std::min(cursor, value.size());
    const auto changed = [&] {
        if (query_field) OnQueryChanged();
        else OnReplacementChanged();
    };
    if (MatchesShortcut(event, ShortcutModifier::Ctrl, 'a')) {
        select_all = true;
        cursor = value.size();
        return true;
    }
    if (IsBackspace(event)) {
        if (select_all) {
            value.clear();
            cursor = 0;
            select_all = false;
        } else if (cursor > 0) {
            const std::size_t previous =
                utils::PreviousUtf8CodepointStart(value, cursor);
            value.erase(previous, cursor - previous);
            cursor = previous;
        }
        changed();
        return true;
    }
    if (IsDelete(event)) {
        if (select_all) {
            value.clear();
            cursor = 0;
            select_all = false;
        } else if (cursor < value.size()) {
            const std::size_t next =
                utils::NextUtf8CodepointStart(value, cursor);
            value.erase(cursor, next - cursor);
        }
        changed();
        return true;
    }
    if (event == ftxui::Event::ArrowLeft) {
        select_all = false;
        if (cursor > 0) cursor = utils::PreviousUtf8CodepointStart(value, cursor);
        return true;
    }
    if (event == ftxui::Event::ArrowRight) {
        select_all = false;
        if (cursor < value.size()) cursor = utils::NextUtf8CodepointStart(value, cursor);
        return true;
    }
    if (event == ftxui::Event::Home) {
        select_all = false;
        cursor = 0;
        return true;
    }
    if (event == ftxui::Event::End) {
        select_all = false;
        cursor = value.size();
        return true;
    }
    const auto pasted = ClipboardController::PastedText(event, false);
    if (pasted || event.is_character()) {
        const std::string input = pasted ? *pasted : event.input();
        if (input.empty() || static_cast<unsigned char>(input[0]) < 0x20) {
            return false;
        }
        if (select_all) {
            value.clear();
            cursor = 0;
            select_all = false;
        }
        value.insert(cursor, input);
        cursor += input.size();
        changed();
        return true;
    }
    return false;
}

bool FindReplacePanel::HandleKey(ftxui::Event event) {
    if (event == ftxui::Event::F1) return false;
    if (event == ftxui::Event::Escape) {
        if (confirming_replace_all_) {
            CancelReplaceAll();
            RequestRedraw();
        } else if (close_) {
            close_();
        }
        return true;
    }
    if (event == ftxui::Event::Tab) {
        CycleFocus(1);
        RequestRedraw();
        return true;
    }
    if (event == ftxui::Event::TabReverse || event.input() == "Shift+Tab" ||
        event.input() == "\x1B[Z") {
        CycleFocus(-1);
        RequestRedraw();
        return true;
    }
    if (event == ftxui::Event::F3) {
        MoveSelection(1);
        return true;
    }

    const bool query_field = focus_ == Field::Query;
    const bool replacement_field = focus_ == Field::ReplaceInput && IsEnabled(focus_);
    if (query_field) {
        if (event == ftxui::Event::ArrowDown || event == ftxui::Event::Return) {
            if (!results_.empty()) {
                focus_ = Field::Results;
                ActivateSelected();
            }
            return true;
        }
        if (HandleFieldKey(std::move(event), query_, query_cursor_,
                query_select_all_, true)) {
            return true;
        }
        return true;
    }
    if (replacement_field) {
        if (event == ftxui::Event::ArrowDown || event == ftxui::Event::Return) {
            focus_ = Field::Replace;
            return true;
        }
        if (HandleFieldKey(std::move(event), replacement_, replacement_cursor_,
                replacement_select_all_, false)) {
            return true;
        }
        return true;
    }

    if (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown) {
        MoveSelection(event == ftxui::Event::ArrowUp ? -1 : 1);
        return true;
    }
    if ((event == ftxui::Event::Return || event.input() == " ") && IsEnabled(focus_)) {
        switch (focus_) {
            case Field::Close:
                if (close_) close_();
                return true;
            case Field::ToggleReplace:
                ToggleReplace();
                return true;
            case Field::MatchCase:
                ToggleMatchCase();
                return true;
            case Field::WholeWord:
                ToggleWholeWord();
                return true;
            case Field::Clear:
                ClearQuery();
                return true;
            case Field::Previous:
                MoveSelection(-1);
                return true;
            case Field::Next:
                MoveSelection(1);
                return true;
            case Field::Replace:
                ReplaceSelected();
                return true;
            case Field::ReplaceAll:
                BeginReplaceAll();
                return true;
            case Field::ConfirmReplaceAll:
                ConfirmReplaceAll();
                return true;
            case Field::CancelReplaceAll:
                CancelReplaceAll();
                RequestRedraw();
                return true;
            case Field::Results:
                ActivateSelected();
                return true;
            default:
                break;
        }
    }
    return true;
}

void FindReplacePanel::ToggleReplace() {
    if (!IsEnabled(Field::ToggleReplace)) return;
    CancelReplaceAll();
    feedback_.clear();
    tab_ = tab_ == FindReplaceTab::Find
        ? FindReplaceTab::Replace : FindReplaceTab::Find;
    RequestRedraw();
}

void FindReplacePanel::HandleMouse(ftxui::Event event) {
    const auto& mouse = event.mouse();
    const auto hit = [&](const ftxui::Box& box) { return ContainsPoint(box, mouse.x, mouse.y); };
    if (IsWheel(event)) {
        if (hit(results_view_box_)) {
            UpdateResultViewport();
            const int delta = mouse.button == ftxui::Mouse::WheelUp ? -3 : 3;
            int next = static_cast<int>(result_scroll_) + delta;
            const std::size_t page = std::max<std::size_t>(1, result_visible_rows_);
            const std::size_t max_scroll =
                results_.size() > page ? results_.size() - page : 0;
            next = std::clamp(next, 0, static_cast<int>(max_scroll));
            result_scroll_ = static_cast<std::size_t>(next);
            RequestRedraw();
        }
        return;
    }
    if (!IsPrimaryPress(event)) return;

    if (hit(close_box_)) {
        if (close_) close_();
        return;
    }
    if (hit(toggle_replace_box_)) {
        FocusField(Field::ToggleReplace);
        ToggleReplace();
        return;
    }
    if (hit(match_case_box_)) {
        focus_ = Field::MatchCase;
        ToggleMatchCase();
        return;
    }
    if (hit(whole_word_box_)) {
        focus_ = Field::WholeWord;
        ToggleWholeWord();
        return;
    }
    if (hit(query_box_)) {
        const auto now = std::chrono::steady_clock::now();
        const bool double_click = last_clicked_field_ == Field::Query &&
            now - last_field_click_ <= std::chrono::milliseconds(kDoubleClickMs);
        last_clicked_field_ = Field::Query;
        last_field_click_ = now;
        focus_ = Field::Query;
        if (double_click) {
            query_select_all_ = true;
            query_cursor_ = query_.size();
        } else {
            query_select_all_ = false;
            query_cursor_ = query_.size();
        }
        RequestRedraw();
        return;
    }
    if (hit(clear_box_) && IsEnabled(Field::Clear)) {
        ClearQuery();
        return;
    }
    if (hit(previous_box_) && IsEnabled(Field::Previous)) {
        focus_ = Field::Previous;
        MoveSelection(-1);
        return;
    }
    if (hit(next_box_) && IsEnabled(Field::Next)) {
        focus_ = Field::Next;
        MoveSelection(1);
        return;
    }
    if (hit(replacement_box_) && IsEnabled(Field::ReplaceInput)) {
        const auto now = std::chrono::steady_clock::now();
        const bool double_click = last_clicked_field_ == Field::ReplaceInput &&
            now - last_field_click_ <= std::chrono::milliseconds(kDoubleClickMs);
        last_clicked_field_ = Field::ReplaceInput;
        last_field_click_ = now;
        focus_ = Field::ReplaceInput;
        if (double_click) {
            replacement_select_all_ = true;
            replacement_cursor_ = replacement_.size();
        } else {
            replacement_select_all_ = false;
            replacement_cursor_ = replacement_.size();
        }
        RequestRedraw();
        return;
    }
    if (hit(replace_box_) && IsEnabled(Field::Replace)) {
        focus_ = Field::Replace;
        ReplaceSelected();
        return;
    }
    if (hit(replace_all_box_) && IsEnabled(Field::ReplaceAll)) {
        BeginReplaceAll();
        return;
    }
    if (hit(cancel_replace_all_box_) && IsEnabled(Field::CancelReplaceAll)) {
        CancelReplaceAll();
        RequestRedraw();
        return;
    }
    if (hit(confirm_replace_all_box_) && IsEnabled(Field::ConfirmReplaceAll)) {
        ConfirmReplaceAll();
        return;
    }
    if (!hit(results_view_box_)) return;
    for (std::size_t i = 0; i < result_row_boxes_.size(); ++i) {
        if (hit(result_row_boxes_[i])) {
            selected_ = result_slice_start_ + i;
            EnsureSelectedVisible();
            focus_ = Field::Results;
            ActivateSelected();
            return;
        }
    }
}

bool FindReplacePanel::OnEvent(ftxui::Event event) {
    if (!open_) return false;
    if (event.is_mouse()) {
        if (!Contains(event.mouse().x, event.mouse().y)) return false;
        if (IsPrimaryPress(event)) focused_ = true;
        HandleMouse(std::move(event));
        return true;
    }
    return HandleKey(std::move(event));
}

ftxui::Element FindReplacePanel::RenderHeader() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    toggle_replace_box_ = kNoHitbox;
    return hbox({
        text(" Find") | bold | color(theme.modal_accent),
        filler(),
        IsEnabled(Field::ToggleReplace)
            ? RenderButton(tab_ == FindReplaceTab::Replace ? "− Replace" : "+ Replace",
                  Field::ToggleReplace) | reflect(toggle_replace_box_)
            : emptyElement(),
        RenderButton("×", Field::Close) | reflect(close_box_),
    });
}

ftxui::Element FindReplacePanel::RenderOption(const std::string& label,
    bool selected, Field field) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Element element = text(std::string(" ") + (selected ? "[x] " : "[ ] ") + label);
    if (selected) {
        element = element | bgcolor(theme.button_selected_bg) |
            color(theme.button_selected_fg);
    } else {
        element = element | color(theme.modal_text_color);
    }
    if (focused_ && focus_ == field) {
        element = element | bold;
    }
    return element;
}

ftxui::Element FindReplacePanel::RenderOptions() {
    using namespace ftxui;
    return hbox({
        RenderOption("Match case", options_.match_case, Field::MatchCase) |
            reflect(match_case_box_),
        RenderOption("Whole word", options_.whole_word, Field::WholeWord) |
            reflect(whole_word_box_),
    });
}

ftxui::Element FindReplacePanel::RenderQueryField() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return FieldElement(theme, query_, query_cursor_,
        focused_ && focus_ == Field::Query, query_select_all_, "Find text") |
        xflex | reflect(query_box_);
}

ftxui::Element FindReplacePanel::RenderReplacementField(const char* placeholder) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return FieldElement(theme, replacement_, replacement_cursor_,
        focused_ && focus_ == Field::ReplaceInput, replacement_select_all_,
        placeholder) | xflex | reflect(replacement_box_);
}

ftxui::Element FindReplacePanel::RenderButton(const std::string& label,
    Field field, bool enabled) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Element element = text(" " + label + " ") |
        color(enabled ? theme.modal_text_color : theme.button_disabled_fg);
    if (enabled && focused_ && focus_ == field) {
        element = element | bgcolor(theme.button_focused_bg) |
            color(theme.button_focused_fg) | bold;
    }
    return element;
}

ftxui::Element FindReplacePanel::RenderResults() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements rows;
    result_row_boxes_.clear();
    if (!target_) {
        rows.push_back(text(" No search target") | dim | color(theme.gutter));
    } else if (!target_->IsAvailable()) {
        rows.push_back(text(" " + target_->UnavailableMessage()) |
            color(theme.modal_text_color) | xflex);
    } else if (query_.empty()) {
        rows.push_back(text(" Type to search") | dim | color(theme.gutter));
    } else if (results_.empty()) {
        rows.push_back(text(" No matches") | dim | color(theme.gutter));
    } else {
        const std::size_t page = std::max<std::size_t>(1, result_visible_rows_);
        const std::size_t start = std::min(result_scroll_, results_.size() - 1);
        const std::size_t end = std::min(results_.size(), start + page + 1);
        result_slice_start_ = start;
        result_row_boxes_.assign(end - start, kNoHitbox);
        for (std::size_t index = start; index < end; ++index) {
            const FindResult& result = results_[index];
            const bool selected = index == selected_;
            const bool active = selected && activated_;
            const ftxui::Color text_color = selected
                ? theme.modal_selected_item_fg : theme.modal_text_color;
            Element label = text(" " + result.label) |
                color(selected ? theme.modal_selected_item_fg : theme.gutter) |
                dim;
            Element preview = hbox({
                text(" "),
                HighlightedPreview(theme, result.preview,
                    result.preview_match_start, result.preview_match_length,
                    active, text_color),
                filler(),
            });
            Element row = vbox({std::move(label), std::move(preview)}) |
                reflect(result_row_boxes_[index - start]);
            if (selected) {
                row = row | bgcolor(theme.modal_selected_item_bg) |
                    color(theme.modal_selected_item_fg);
            }
            rows.push_back(std::move(row));
        }
    }
    rows.push_back(filler());
    Element body = vbox(std::move(rows)) | yframe | yflex |
        reflect(results_view_box_);
    return body;
}

ftxui::Element FindReplacePanel::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    const bool replace_tab = tab_ == FindReplaceTab::Replace;
    const bool target_available = target_ && target_->IsAvailable();
    UpdateResultViewport();
    replacement_box_ = replace_box_ = replace_all_box_ =
        confirm_replace_all_box_ = cancel_replace_all_box_ = kNoHitbox;

    std::string count_label;
    if (!query_.empty() && target_available) {
        count_label = std::to_string(total_matches_);
        count_label += total_matches_ == 1 ? " match" : " matches";
    }

    Elements layout;
    layout.push_back(RenderHeader());
    if (target_) layout.push_back(text(std::string(" ") + target_->ScopeLabel()) |
        color(theme.modal_text_color) | dim);
    layout.push_back(RenderQueryField());
    layout.push_back(RenderOptions());
    layout.push_back(hbox({
        filler(),
        RenderButton("Clear", Field::Clear, IsEnabled(Field::Clear)) | reflect(clear_box_),
        RenderButton("Prev", Field::Previous, IsEnabled(Field::Previous)) | reflect(previous_box_),
        RenderButton("Next", Field::Next, IsEnabled(Field::Next)) | reflect(next_box_),
    }));

    if (replace_tab) {
        if (target_available && !IsEnabled(Field::ReplaceInput)) {
            layout.push_back(text(" Read-only: find only") | color(theme.gutter));
        } else if (IsEnabled(Field::ReplaceInput)) {
            layout.push_back(RenderReplacementField("Replacement"));
            if (confirming_replace_all_) {
                layout.push_back(text(std::string(replacement_.empty() ? " Delete " : " Replace ") +
                    count_label + "?") | bold | color(theme.modal_accent));
                layout.push_back(hbox({
                    RenderButton("Cancel", Field::CancelReplaceAll) | reflect(cancel_replace_all_box_),
                    RenderButton("Apply", Field::ConfirmReplaceAll) | reflect(confirm_replace_all_box_),
                    filler(),
                }));
            } else {
                layout.push_back(hbox({
                    RenderButton("Replace", Field::Replace, IsEnabled(Field::Replace)) |
                        reflect(replace_box_),
                    RenderButton("Replace All", Field::ReplaceAll, IsEnabled(Field::ReplaceAll)) |
                        reflect(replace_all_box_),
                    filler(),
                }));
            }
        }
    }

    layout.push_back(separator() | color(theme.gutter));
    if (!count_label.empty()) layout.push_back(text(" " + count_label) | dim | color(theme.gutter));
    if (total_matches_ > results_.size()) {
        layout.push_back(text(" Showing first " + std::to_string(results_.size())) |
            color(theme.modal_text_color) | dim);
    }
    if (!feedback_.empty()) {
        layout.push_back(paragraph(" " + feedback_) | color(theme.modal_text_color) |
            size(HEIGHT, LESS_THAN, 3));
    }
    layout.push_back(RenderResults() | yflex);

    return vbox(std::move(layout)) | bgcolor(theme.background) |
        reflect(panel_box_) | yflex;
}

} // namespace textlt
