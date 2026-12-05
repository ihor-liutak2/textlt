#include "modal_window.hpp"

#include <algorithm>
#include <utility>

#include "ui_button.hpp"
#include "ftxui/screen/string.hpp"
#include "ftxui/screen/terminal.hpp"

namespace textlt {

namespace {

constexpr size_t kMaximumFooterButtons = 8;

} // namespace

ModalWindow::ModalWindow(std::shared_ptr<IModalContent> content,
                         const Theme* theme,
                         OnCloseCallback on_close)
    : content_(std::move(content)),
      theme_(theme),
      on_close_(std::move(on_close)) {
    header_close_button_ = ftxui::Button(MakeTextButtonOption("■", [this] {
        if (on_close_) {
            on_close_();
        }
    }));

    RebuildChildren();
}

ftxui::ButtonOption ModalWindow::MakeTextButtonOption(const std::string& label,
                                                      ButtonCallback callback,
                                                      ButtonRole role,
                                                      ButtonEnabledCallback enabled) const {
    ButtonSpec spec = ButtonSpecFromLabel(label, role);
    if (label == "■") {
        spec.caption = "■";
        spec.role = ButtonRole::Cancel;
        spec.variant = ButtonVariant::ColoredBrackets;
        spec.size = ButtonSize::Normal;
    }

    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = [callback = std::move(callback), enabled] {
        if ((!enabled || enabled()) && callback) {
            callback();
        }
    };
    option.transform = [this, spec = std::move(spec), enabled](const ftxui::EntryState& state) mutable {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        spec.enabled = !enabled || enabled();
        if (spec.caption == "■") {
            return RenderButton(theme, spec, state.focused || state.active);
        }
        return RenderModalFlatButton(theme, spec, state.focused || state.active);
    };
    return option;
}

void ModalWindow::SetFooterText(std::string text) {
    footer_text_ = std::move(text);
}

void ModalWindow::SetFooterVisible(bool visible) {
    if (show_footer_ == visible) {
        return;
    }
    show_footer_ = visible;
    RebuildChildren();
}

void ModalWindow::SetHeaderCloseVisible(bool visible) {
    if (show_header_close_ == visible) {
        return;
    }
    show_header_close_ = visible;
    RebuildChildren();
}

void ModalWindow::SetMaximizeEnabled(bool enabled) {
    if (maximize_enabled_ == enabled) {
        return;
    }
    maximize_enabled_ = enabled;
    if (enabled) {
        ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
        option.on_click = [this] { ToggleMaximized(); };
        option.transform = [this](const ftxui::EntryState& state) {
            const Theme& theme = theme_ ? *theme_ : FallbackTheme();
            const auto spec = ButtonSpecFromLabel(
                maximized_ ? "Restore" : "Maximize", ButtonRole::Utility);
            return RenderModalFlatButton(theme, spec, state.focused || state.active, 1);
        };
        header_maximize_button_ = ftxui::Button(std::move(option));
    } else {
        maximized_ = false;
    }
    RebuildChildren();
}

void ModalWindow::ToggleMaximized() {
    maximized_ = !maximized_;
    content_->GetMainComponent()->TakeFocus();
}

void ModalWindow::SetBodyWidth(int columns) {
    modal_width_ = std::max(20, columns + 2);
    modal_size_overridden_ = true;
}

void ModalWindow::SetModalSize(int columns, int rows) {
    modal_width_ = std::max(20, columns);
    modal_height_ = std::max(0, rows);
    modal_size_overridden_ = true;
}

void ModalWindow::RebuildChildren() {
    DetachAllChildren();
    Add(content_->GetMainComponent());
    if (maximize_enabled_) {
        Add(header_maximize_button_);
    }
    if (show_header_close_) {
        Add(header_close_button_);
    }
    if (show_footer_) {
        for (const auto& button : footer_buttons_) {
            Add(button);
        }
    }
    if (active_child_index_ >= ChildCount()) {
        active_child_index_ = 0;
    }
}

void ModalWindow::SetFooterButtons(std::vector<FooterButton> buttons, size_t left_aligned_count, bool separate_status) {
    separate_footer_status_ = separate_status;
    footer_buttons_.clear();
    footer_button_enabled_.clear();
    footer_button_widths_.clear();
    const size_t count = std::min(buttons.size(), kMaximumFooterButtons);
    left_aligned_footer_count_ = std::min(left_aligned_count, count);
    footer_buttons_.reserve(count);

    for (size_t index = 0; index < count; ++index) {
        auto callback = std::move(buttons[index].on_click);
        auto enabled = std::move(buttons[index].enabled);
        footer_button_enabled_.push_back(enabled);
        footer_button_widths_.push_back(ftxui::string_width(
            ButtonCaptionText(ButtonSpecFromLabel(buttons[index].label, buttons[index].role))) + 4);
        footer_buttons_.push_back(ftxui::Button(MakeTextButtonOption(
            buttons[index].label,
            [callback = std::move(callback)] {
                if (callback) {
                    callback();
                }
            },
            buttons[index].role,
            std::move(enabled))));
    }
    RebuildChildren();
}

ftxui::Component ModalWindow::ActiveChild() {
    if (children().empty()) {
        return nullptr;
    }
    active_child_index_ = std::min(active_child_index_, children().size() - 1);
    if (!IsChildEnabled(active_child_index_)) {
        active_child_index_ = 0;
    }
    return children()[active_child_index_];
}

void ModalWindow::SetActiveChild(ftxui::ComponentBase* child) {
    for (size_t index = 0; index < children().size(); ++index) {
        if (children()[index].get() == child) {
            active_child_index_ = index;
            return;
        }
    }
}

bool ModalWindow::IsChildEnabled(size_t child_index) const {
    const size_t footer_start = 1 + size_t(maximize_enabled_) + size_t(show_header_close_);
    if (child_index < footer_start) {
        return true;
    }
    const size_t footer_index = child_index - footer_start;
    if (footer_index >= footer_button_enabled_.size()) {
        return true;
    }
    const auto& enabled = footer_button_enabled_[footer_index];
    return !enabled || enabled();
}

void ModalWindow::MoveActionFocus(int delta) {
    if (children().size() <= 1) {
        return;
    }

    const size_t first = cycle_body_with_footer_ ? 0 : 1;
    const size_t action_count = children().size() - first;
    long long current = active_child_index_ < first
        ? (delta > 0 ? -1 : 0)
        : static_cast<long long>(active_child_index_ - first);
    for (size_t attempt = 0; attempt < action_count; ++attempt) {
        current += delta;
        const long long wrapped =
            (current % static_cast<long long>(action_count) +
             static_cast<long long>(action_count)) %
            static_cast<long long>(action_count);
        const size_t candidate = first + static_cast<size_t>(wrapped);
        if (IsChildEnabled(candidate)) {
            active_child_index_ = candidate;
            return;
        }
    }
    active_child_index_ = 0;
}

void ModalWindow::AppendHeaderActions(ftxui::Elements& row) {
    if (maximize_enabled_) {
        row.push_back(header_maximize_button_->Render());
    }
    if (show_header_close_) {
        row.push_back(header_close_button_->Render());
    }
}

ftxui::Element ModalWindow::RenderHeader(const Theme& theme) {
    using namespace ftxui;

    Elements row = {
        text(" " + content_->GetTitle()) | bold | color(theme.modal_accent) |
            (maximize_enabled_ ? xflex : size(WIDTH, EQUAL, std::max(1, BodyWidth() - 6))),
    };

    if (show_header_close_ || maximize_enabled_) {
        row.push_back(filler());
        AppendHeaderActions(row);
    }

    return hbox(std::move(row)) |
        bgcolor(theme.modal_background) |
        color(theme.modal_text_color);
}

ftxui::Element ModalWindow::RenderBody(const Theme& theme) {
    using namespace ftxui;

    Element body = content_->Render() |
        size(WIDTH, EQUAL, BodyWidth());
    if (body_frame_scrolling_) {
        body = body |
            yframe |
            vscroll_indicator;
    } else {
        body = body |
            size(HEIGHT, EQUAL, BodyHeight());
    }

    return body |
        reflect(body_box_) |
        size(WIDTH, EQUAL, BodyWidth()) |
        size(HEIGHT, EQUAL, BodyHeight()) |
        bgcolor(theme.modal_input_bg) |
        color(theme.modal_input_fg);
}

std::vector<std::pair<size_t, size_t>> ModalWindow::FooterButtonRows() const {
    std::vector<std::pair<size_t, size_t>> rows;
    size_t start = 0;
    int width = 0;
    for (size_t i = 0; i < footer_button_widths_.size(); ++i) {
        if (i > start && width + footer_button_widths_[i] + 1 > BodyWidth()) {
            rows.emplace_back(start, i);
            start = i;
            width = 0;
        }
        width += footer_button_widths_[i] + (i > start ? 1 : 0);
    }
    if (start < footer_buttons_.size()) rows.emplace_back(start, footer_buttons_.size());
    return rows;
}

ftxui::Element ModalWindow::RenderFooter(const Theme& theme) {
    using namespace ftxui;

    if (content_ && content_->HasCustomFooter()) {
        return content_->RenderCustomFooter() |
            bgcolor(theme.modal_background) |
            color(theme.modal_text_color) |
            size(WIDTH, EQUAL, BodyWidth()) |
            size(HEIGHT, EQUAL, std::max(1, content_->GetCustomFooterHeight()));
    }

    const std::string footer_text =
        content_ && !content_->GetFooterText().empty()
            ? content_->GetFooterText()
            : footer_text_;
    Elements button_row;
    for (size_t index = 0; index < footer_buttons_.size(); ++index) {
        if (index == left_aligned_footer_count_) {
            button_row.push_back(filler());
        } else if (index > 0) {
            button_row.push_back(text(" "));
        }
        button_row.push_back(footer_buttons_[index]->Render());
    }
    if (left_aligned_footer_count_ == footer_buttons_.size()) {
        button_row.push_back(filler());
    }

    const auto footer_style = [&](Element element) {
        return element |
            bgcolor(theme.modal_background) |
            color(theme.modal_text_color) |
            size(WIDTH, EQUAL, BodyWidth());
    };

    if (content_ && content_->FooterTextAboveButtons() && !footer_text.empty()) {
        Elements rows = {
            footer_style(hbox({
                text(" " + footer_text + " ") | dim | color(theme.modal_text_color),
                filler(),
            })),
        };
        if (separate_footer_status_) {
            rows.push_back(content_ && content_->FooterStatusSeparatorAsGap()
                ? footer_style(text(" "))
                : separator() | color(theme.modal_border));
        }
        const auto wrapped = wrap_footer_buttons_ ? FooterButtonRows()
            : std::vector<std::pair<size_t, size_t>>{};
        if (wrapped.size() <= 1) {
            rows.push_back(footer_style(hbox(std::move(button_row))));
        } else {
            for (const auto& [begin, end] : wrapped) {
                Elements actions;
                for (auto i = begin; i < end; ++i) {
                    if (i > begin) actions.push_back(text(" "));
                    actions.push_back(footer_buttons_[i]->Render());
                }
                actions.push_back(filler());
                rows.push_back(footer_style(hbox(std::move(actions))));
            }
        }
        return vbox(std::move(rows));
    }

    Elements row;
    if (!footer_text.empty()) {
        row.push_back(text(" " + footer_text + " ") |
                      dim |
                      color(theme.modal_text_color));
    }
    row.insert(row.end(), button_row.begin(), button_row.end());
    if (footer_text.empty() && footer_buttons_.empty()) {
        row.push_back(text(" "));
    }
    return footer_style(hbox(std::move(row)));
}

int ModalWindow::ModalWidth() const {
    if (maximized_) {
        return std::max(1, ftxui::Terminal::Size().dimx);
    }
    if (!modal_size_overridden_ && content_) {
        const ModalSizePreference preference = content_->GetModalSizePreference();
        if (preference.width > 0) {
            return std::max(20, preference.width);
        }
    }
    return modal_width_;
}

int ModalWindow::ModalHeight() const {
    if (maximized_) {
        return std::max(1, ftxui::Terminal::Size().dimy);
    }
    if (!modal_size_overridden_ && content_) {
        const ModalSizePreference preference = content_->GetModalSizePreference();
        if (preference.height > 0) {
            return std::max(0, preference.height);
        }
    }
    return modal_height_;
}

int ModalWindow::BodyWidth() const {
    return std::max(1, ModalWidth() - 2);
}

int ModalWindow::BodyHeight() const {
    const int modal_height = ModalHeight();
    if (modal_height > 0) {
        int used_rows = 2;
        if (show_header_ && FrameStyle() == ModalFrameStyle::HeaderInsideBorder) {
            used_rows += 2;
        }
        if (show_footer_) {
            used_rows += static_cast<int>(show_footer_separator_);
            used_rows += content_ && content_->HasCustomFooter()
                ? std::max(1, content_->GetCustomFooterHeight())
                : content_ && content_->FooterTextAboveButtons()
                    ? 2 + int(separate_footer_status_) : 1;
            if (wrap_footer_buttons_) used_rows += std::max(0, static_cast<int>(FooterButtonRows().size()) - 1);
        }
        return std::max(1, modal_height - used_rows);
    }
    return max_body_height_;
}

ModalFrameStyle ModalWindow::FrameStyle() const {
    return content_ ? content_->GetModalFrameStyle() : ModalFrameStyle::HeaderInsideBorder;
}

ftxui::Element ModalWindow::OnRender() {
    using namespace ftxui;
    const Theme& current_theme = theme_ ? *theme_ : FallbackTheme();
    const ModalFrameStyle frame_style = FrameStyle();

    Elements rows;
    if (show_header_ && frame_style == ModalFrameStyle::HeaderInsideBorder) {
        rows.push_back(RenderHeader(current_theme));
        rows.push_back(separator() | color(current_theme.modal_border));
    }

    rows.push_back(RenderBody(current_theme));

    if (show_footer_) {
        if (show_footer_separator_) {
            rows.push_back(separator() | color(current_theme.modal_border));
        }
        rows.push_back(RenderFooter(current_theme));
    }

    Element framed = vbox(std::move(rows));
    if (frame_style == ModalFrameStyle::TitleInBorder) {
        Element title = content_ ? content_->RenderTitle() : text("");
        if (show_header_close_ || maximize_enabled_) {
            Elements title_row = {std::move(title), filler()};
            AppendHeaderActions(title_row);
            title = hbox(std::move(title_row)) | size(WIDTH, EQUAL, BodyWidth());
        }
        framed = window(
            title,
            framed);
    } else {
        framed = framed | border;
    }

    return framed |
        bgcolor(current_theme.modal_background) |
        color(current_theme.modal_border) |
        clear_under |
        size(WIDTH, EQUAL, ModalWidth()) |
        (ModalHeight() > 0
            ? size(HEIGHT, EQUAL, ModalHeight())
            : size(HEIGHT, LESS_THAN, max_body_height_ + 6));
}

bool ModalWindow::OnEvent(ftxui::Event event) {
    if (content_ && content_->HasExclusiveInput()) {
        content_->GetMainComponent()->OnEvent(std::move(event));
        return true;
    }
    if (maximize_enabled_ && event == ftxui::Event::F11) {
        ToggleMaximized();
        return true;
    }
    if (event.is_mouse()) {
        if (ComponentBase::OnEvent(event)) {
            return true;
        }
        return true;
    }

    if ((event == ftxui::Event::ArrowLeft || event == ftxui::Event::ArrowRight) &&
        active_child_index_ == 0) {
        if (ftxui::Component active = ActiveChild()) {
            active->OnEvent(event);
        }
        return true;
    }

    if ((event == ftxui::Event::Tab || event == ftxui::Event::TabReverse) &&
        active_child_index_ == 0) {
        if (ftxui::Component active = ActiveChild()) {
            if (active->OnEvent(event)) {
                return true;
            }
        }
    }

    if (event == ftxui::Event::ArrowLeft || event == ftxui::Event::TabReverse) {
        MoveActionFocus(-1);
        return true;
    }

    if (event == ftxui::Event::ArrowRight || event == ftxui::Event::Tab) {
        MoveActionFocus(1);
        return true;
    }

    if (ftxui::Component active = ActiveChild()) {
        if (active->OnEvent(event)) {
            return true;
        }
    }

    if (event == ftxui::Event::Escape) {
        if (on_close_) {
            on_close_();
        }
        return true;
    }

    return true;
}

} // namespace textlt
