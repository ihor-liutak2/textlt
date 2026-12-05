ftxui::Element SearchFilesModalContent::RenderSearchTab() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto terminal = Terminal::Size();

    auto query = query_input_->Render() | bgcolor(theme.modal_input_bg) |
        color(theme.modal_input_fg) | xflex;
    auto scope = text(DirectorySummaryText() + " · " + MaskName()) |
        color(theme.modal_text_color) | dim;

    Elements commands = {search_target_button_->Render(), run_search_button_->Render(),
                         history_button_->Render(), filler()};
    Elements rows = {std::move(query)};
    if (terminal.dimx >= 58) {
        commands.push_back(search_paste_button_->Render());
        commands.push_back(search_clear_button_->Render());
    }
    rows.push_back(hbox(std::move(commands)));
    if (terminal.dimx < 58) {
        rows.push_back(hbox({
            filler(), search_paste_button_->Render(), search_clear_button_->Render(),
        }));
    }
    if (terminal.dimy >= 15) {
        rows.push_back(std::move(scope));
    }
    if (terminal.dimy >= 22) {
        rows.push_back(text(""));
    }
    if (search_panel_ == History) {
        rows.push_back(text("Recent searches") | bold | color(theme.modal_accent));
        rows.push_back(RenderHistory() | yflex);
        return vbox(std::move(rows));
    }
    if (completed_search_) {
        rows.push_back(text(
            std::string(SearchTargetLabel(completed_search_->target)) + " · " +
            TrimForDisplay(completed_search_->query, 42)) | bold | color(theme.modal_accent));
        rows.push_back(text(StatusText()) | dim | color(theme.modal_text_color));
    }
    rows.push_back(RenderResultList() | yflex);
    if (!summary_.matches.empty()) {
        if (terminal.dimy >= 15) {
            if (terminal.dimy >= 22) {
                rows.push_back(text(""));
            }
            rows.push_back(RenderSelectedResultPreview());
        }
        rows.push_back(RenderActions(result_actions_));
    }
    return vbox(std::move(rows));
}

ftxui::Element SearchFilesModalContent::RenderOptionsTab() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    return vbox({
        hbox({
            text("File mask  ") | bold | color(theme.modal_accent),
            text(TrimForDisplay(MaskName(), 28)),
            filler(),
            mask_picker_button_->Render(),
        }),
        hbox({
            text("Preview  ") | bold | color(theme.modal_accent),
            text("Before "),
            context_before_input_component_->Render(),
            text("   After "),
            context_after_input_component_->Render(),
            Terminal::Size().dimx >= 46 ? text("  lines (0–5)") | dim : emptyElement(),
        }),
        Terminal::Size().dimy >= 18 ? text("") : emptyElement(),
        hbox({
            text("Directories") | bold | color(theme.modal_accent),
            filler(),
            toggle_directory_button_->Render(),
            all_directories_button_->Render(),
            none_directories_button_->Render(),
        }),
        text(DirectorySummaryText()) | color(theme.modal_text_color) | dim,
        RenderDirectoryList() | yflex,
    });
}

ftxui::Element SearchFilesModalContent::RenderHistory() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (history_.empty()) {
        return text("No recent searches.") | color(theme.modal_text_color);
    }
    history_row_boxes_.resize(history_labels_.size());
    return history_list_component_->Render() | vscroll_indicator | yframe |
        reflect(history_list_box_);
}

std::string SearchFilesModalContent::MaskName() const {
    const auto& mask = mask_sets_[selected_mask_set_];
    return masks_ == mask.value ? mask.name : "Custom mask";
}

ftxui::Element SearchFilesModalContent::RenderDirectoryList() {
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    if (directory_labels_.empty()) {
        return ftxui::text("No directories.") | ftxui::color(theme.modal_text_color);
    }

    directory_row_boxes_.resize(directory_labels_.size());
    return directory_list_component_->Render() |
        ftxui::vscroll_indicator | ftxui::yframe | ftxui::reflect(directory_list_box_);
}

ftxui::Element SearchFilesModalContent::RenderResultList() {
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    if (summary_.matches.empty()) {
        const std::string message = !completed_search_ ? "Enter a query to search."
            : summary_.HasErrors() ? summary_.FirstError() : "No matches.";
        return ftxui::text(message) |
            ftxui::color(theme.modal_text_color) |
            ftxui::frame;
    }

    result_row_boxes_.resize(result_labels_.size());
    return result_list_component_->Render() |
        ftxui::vscroll_indicator |
        ftxui::frame |
        ftxui::reflect(result_list_box_);
}

ftxui::Element SearchFilesModalContent::RenderSelectedResultPreview() const {
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    const int max_index = static_cast<int>(summary_.matches.size() - 1);
    const int safe_index = std::max(0, std::min(max_index, selected_result_));
    const FileSearchMatch& match = summary_.matches[static_cast<size_t>(safe_index)];

    if (match.line_number == 0) {
        return ftxui::text(ToDisplayPath(match.path)) | ftxui::color(theme.modal_accent);
    }

    ftxui::Elements rows;
    rows.push_back(
        ftxui::text(FormatLocation(match)) |
        ftxui::bold |
        ftxui::color(theme.modal_accent));

    for (const FileSearchContextLine& line : match.before) {
        rows.push_back(RenderContextLine(line));
    }

    rows.push_back(
        ftxui::text(
            "> " +
            FormatLineNumber(match.line_number) +
            " | " +
            TrimForDisplay(match.line_text, 170)) |
        ftxui::bgcolor(theme.modal_selected_item_bg) |
        ftxui::color(theme.modal_selected_item_fg) |
        ftxui::bold | ftxui::focus);

    for (const FileSearchContextLine& line : match.after) {
        rows.push_back(RenderContextLine(line));
    }

    const int preview_height = std::clamp(ftxui::Terminal::Size().dimy / 4,
                                          2, 2 * kMaxContextLines + 2);
    return ftxui::vbox(std::move(rows)) | ftxui::yframe |
        ftxui::size(ftxui::HEIGHT, ftxui::LESS_THAN, preview_height);
}

ftxui::Element SearchFilesModalContent::RenderContextLine(
    const FileSearchContextLine& line) const {
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    return ftxui::text(
        "  " +
        FormatLineNumber(line.line_number) +
        " | " +
        TrimForDisplay(line.text, 170)) |
        ftxui::color(theme.modal_text_color) |
        ftxui::dim;
}

std::string SearchFilesModalContent::StatusText() const {
    std::ostringstream stream;
    const auto matches = summary_.matches.size();
    const auto files = summary_.files_with_matches;
    stream << matches << (matches == 1 ? " match" : " matches")
           << " · " << files << (files == 1 ? " file" : " files")
           << " · " << summary_.files_scanned << " scanned";

    if (summary_.files_skipped > 0) {
        stream << " · " << summary_.files_skipped << " skipped";
    }

    if (summary_.truncated) {
        stream << " · result limit reached";
    }

    if (summary_.HasErrors() && !summary_.matches.empty()) {
        stream << ", warning: " << summary_.FirstError();
    }

    return stream.str();
}

std::string SearchFilesModalContent::DirectorySummaryText() const {
    size_t selected = 0;
    for (const DirectoryChoice& directory : directories_) {
        if (directory.selected) {
            ++selected;
        }
    }

    return std::to_string(selected) + " of " +
        std::to_string(directories_.size()) +
        (directories_.size() == 1 ? " directory selected" : " directories selected");
}

std::string SearchFilesModalContent::FormatLocation(
    const FileSearchMatch& match) const {
    if (match.line_number == 0) {
        return ToDisplayPath(match.relative_path);
    }
    return ToDisplayPath(match.relative_path) +
        ":" +
        std::to_string(match.line_number) +
        ":" +
        std::to_string(match.column);
}

std::string SearchFilesModalContent::FormatLineNumber(size_t line_number) const {
    std::string value = std::to_string(line_number);
    if (value.size() < 6) {
        value.insert(value.begin(), 6 - value.size(), ' ');
    }
    return value;
}

std::string SearchFilesModalContent::TrimForDisplay(
    const std::string& text,
    size_t max_size) const {
    if (static_cast<size_t>(ftxui::string_width(text)) <= max_size) {
        return text;
    }

    std::string trimmed;
    const size_t width = max_size > 3 ? max_size - 3 : max_size;
    const auto cells = ftxui::Utf8ToGlyphs(text);
    for (size_t i = 0; i < width && i < cells.size(); ++i) {
        if (i + 1 == width && i + 1 < cells.size() && cells[i + 1].empty()) {
            break;
        }
        trimmed += cells[i];
    }
    return max_size > 3 ? trimmed + "..." : trimmed;
}
