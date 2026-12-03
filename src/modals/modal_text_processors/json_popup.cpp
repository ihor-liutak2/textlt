void TextProcessorsModalContent::BuildJsonPopupControls() {
    using namespace ftxui;
    Components form;
    for (size_t index = 0; index < param_values_.size(); ++index) {
        InputOption option;
        option.multiline = true;
        option.cursor_position = &param_cursors_[index];
        option.transform = [this](InputState state) {
            return (theme_ ? *theme_ : FallbackTheme()).InputTransform(std::move(state));
        };
        json_inputs_.push_back(ClipboardController::MakeInput(&param_values_[index], "", option));
        form.push_back(Maybe(json_inputs_.back(), [this, index] {
            return json_param_parser_ && index < json_param_parser_->params.size();
        }));
    }

    json_apply_button_ = Button(MakePopupFlatButtonOption("Apply", [this] {
        SubmitJsonParameters();
    }, theme_, ButtonRole::Primary));
    json_close_button_ = Button(MakePopupHeaderCloseButtonOption([this] { CloseJsonPopup(); }, theme_));
    form.push_back(json_apply_button_);
    form.push_back(json_close_button_);

    json_copy_button_ = Button(MakePopupFlatButtonOption("Copy", [this] {
        json_copy_status_ = copy_text_(report_text_) ? "Copied." : ClipboardController::kWriteFailed;
    }, theme_, ButtonRole::Primary));
    json_report_close_button_ = Button(MakePopupHeaderCloseButtonOption([this] { CloseJsonPopup(); }, theme_));
    json_parameter_controls_ = Container::Vertical(std::move(form));
    json_report_controls_ = Container::Horizontal({
        Maybe(json_copy_button_, [this] { return static_cast<bool>(copy_text_); }),
        json_report_close_button_,
    });
}

bool TextProcessorsModalContent::PromptForJsonParameters(
    const TextParserDefinition* parser, std::function<void()> submit) {
    if (!parser || !IsJsonProcessor(*parser) || parser->params.empty()) return false;
    json_param_parser_ = parser;
    status_is_error_ = false;
    json_submit_ = std::move(submit);
    json_popup_layer_ = JsonParameters;
    json_inputs_.front()->TakeFocus();
    return true;
}

void TextProcessorsModalContent::SubmitJsonParameters() {
    auto submit = json_submit_;
    if (!submit) return;
    json_popup_layer_ = NoJsonPopup;
    status_is_error_ = false;
    submit();
    if (status_is_error_ && !AssigningQuickSlot()) {
        json_popup_layer_ = JsonParameters;
    } else {
        json_param_parser_ = nullptr;
        json_submit_ = {};
    }
}

void TextProcessorsModalContent::CloseJsonPopup() {
    json_popup_layer_ = NoJsonPopup;
    json_param_parser_ = nullptr;
    json_submit_ = {};
    json_report_lines_.clear();
}

void TextProcessorsModalContent::ShowJsonReport(const std::string& title) {
    json_report_title_ = title;
    json_report_lines_.clear();
    std::istringstream input(report_text_);
    std::string line;
    while (std::getline(input, line)) json_report_lines_.push_back(std::move(line));
    json_report_top_ = 0;
    json_copy_status_.clear();
    json_popup_layer_ = JsonReport;
    (copy_text_ ? json_copy_button_ : json_report_close_button_)->TakeFocus();
}

bool TextProcessorsModalContent::HandleJsonPopupEvent(ftxui::Event event) {
    using namespace ftxui;
    if (event == Event::Escape) {
        CloseJsonPopup();
        return true;
    }

    if (json_popup_layer_ == JsonParameters) {
        if (event == Event::Return || event.input() == "\x0A") {
            const auto focused = [](const Component& input) { return input->Focused(); };
            if (std::any_of(json_inputs_.begin(), json_inputs_.end(), focused)) {
                SubmitJsonParameters();
                return true;
            }
        }
        return false;
    }

    int next = json_report_top_;
    const int last = std::max(0, static_cast<int>(json_report_lines_.size()) - kJsonReportRows);
    if (event == Event::PageDown) next += kJsonReportRows;
    else if (event == Event::PageUp) next -= kJsonReportRows;
    else if (event == Event::End) next = last;
    else if (event == Event::Home) next = 0;
    else if (event == Event::ArrowDown || (event.is_mouse() && event.mouse().button == Mouse::WheelDown)) ++next;
    else if (event == Event::ArrowUp || (event.is_mouse() && event.mouse().button == Mouse::WheelUp)) --next;
    else return false;
    json_report_top_ = std::clamp(next, 0, last);
    return true;
}

ftxui::Element TextProcessorsModalContent::RenderJsonPopup() const {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements rows;
    if (json_popup_layer_ == JsonParameters) {
        const auto* parser = json_param_parser_;
        for (size_t index = 0; index < parser->params.size(); ++index) {
            const auto& param = parser->params[index];
            rows.push_back(text(" " + param.label) | color(theme.modal_text_color));
            auto input = json_inputs_[index]->Render() | size(HEIGHT, LESS_THAN, 4);
            rows.push_back(RenderEditorPopupInput(std::move(input), theme));
            if (json_inputs_[index]->Focused()) {
                rows.push_back(paragraph(param.description) | dim | color(theme.modal_text_color));
            }
        }
        if (status_is_error_) {
            rows.push_back(paragraph(status_) | color(theme.modal_accent));
        }
        rows.push_back(hbox({filler(), json_apply_button_->Render()}));
        return RenderEditorPopup(parser->name, json_close_button_->Render(), vbox(std::move(rows)), 58, theme);
    }

    const int line_count = static_cast<int>(json_report_lines_.size());
    const int end = std::min(line_count, json_report_top_ + kJsonReportRows);
    for (int line = json_report_top_; line < end; ++line) {
        rows.push_back(text(" " + json_report_lines_[line]) | color(theme.modal_text_color));
    }
    const auto position = line_count > kJsonReportRows
        ? std::to_string(json_report_top_ + 1) + "–" + std::to_string(end) + " of " + std::to_string(line_count)
        : std::string{};
    rows.push_back(hbox({
        text(" " + position) | color(theme.modal_text_color),
        filler(),
        text(json_copy_status_ + " ") | color(theme.modal_text_color),
        copy_text_ ? json_copy_button_->Render() : text(""),
    }));
    return RenderEditorPopup(json_report_title_, json_report_close_button_->Render(), vbox(std::move(rows)), 74, theme);
}
