ftxui::Element FilesModalContent::RenderHeaderRow() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto built_in = BuiltInDirectories();
    const auto active = std::find_if(built_in.begin(), built_in.end(), [&](const auto& directory) {
        return SameDirectory(directory, current_directory_);
    });
    active_builtin_directory_ = static_cast<size_t>(active - built_in.begin());

    Elements buttons;
    for (const auto& button : built_in_directory_buttons_) {
        buttons.push_back(button->Render());
    }
    favorite_boxes_.assign(favorite_directories_.size(), {});
    favorite_remove_boxes_.assign(favorite_directories_.size(), {});
    for (size_t index = 0; index < favorite_directories_.size(); ++index) {
        std::string label = FileManager::PathToUtf8(favorite_directories_[index].filename());
        if (label.empty()) {
            label = FileManager::PathToUtf8(favorite_directories_[index]);
        }
        ButtonSpec spec;
        size_t characters = 0;
        for (const auto& glyph : Utf8ToGlyphs(label)) {
            if (glyph.empty()) {
                continue;
            }
            spec.caption += glyph;
            if (++characters == 15) {
                break;
            }
        }
        spec.role = ButtonRole::Navigation;
        spec.variant = ButtonVariant::Minimal;
        spec.size = ButtonSize::Compact;
        spec.selected = active == built_in.end() &&
            SameDirectory(favorite_directories_[index], current_directory_);
        const ButtonState favorite_state = ResolveButtonState(spec, false);
        const ButtonStyle favorite_style = ResolveButtonStyle(theme, spec.role, favorite_state);
        const Color favorite_color = favorite_state == ButtonState::Normal
            ? ResolveButtonRoleAccent(theme, spec.role)
            : favorite_style.text;
        Element favorite_label = text(
            "  " + ButtonCaptionText(spec) + " ") | color(favorite_color);
        if (favorite_state == ButtonState::Selected) {
            favorite_label = favorite_label |
                bgcolor(favorite_style.background) |
                bold;
        }
        buttons.push_back(hbox({
            favorite_label | reflect(favorite_boxes_[index]),
            text("┊×") |
                color(favorite_color) |
                reflect(favorite_remove_boxes_[index]),
        }));
    }
    return flexbox(std::move(buttons), FlexboxConfig().SetGap(1, 0)) |
        bgcolor(theme.modal_background) | color(theme.modal_text_color);
}

ftxui::Element FilesModalContent::RenderPathInput() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return vbox({
        text(""),
        hbox({
            text(" Path: ") | bold | color(theme.modal_accent),
            path_input_->Render() |
                color(theme.modal_input_fg) |
                bgcolor(theme.modal_input_bg) |
                xflex,
        }),
    });
}

ftxui::Element FilesModalContent::RenderFileNameInput() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (!IsSaveLikeMode()) {
        return text("");
    }
    return hbox({
        vbox({
            text(""),
            text(" File: ") | bold | color(theme.modal_accent),
            text(""),
        }),
        file_name_input_->Render() |
            color(theme.modal_input_fg) |
            bgcolor(theme.modal_input_bg) |
            xflex,
    });
}

ftxui::Element FilesModalContent::RenderOperationButtons() {
    using namespace ftxui;
    return hbox({
        create_dir_button_->Render(),
        text(" "),
        create_file_button_->Render(),
        text(" "),
        rename_button_->Render(),
        text(" "),
        copy_button_->Render(),
        text(" "),
        paste_button_->Render(),
        text(" "),
        delete_button_->Render(),
        text(" "),
        cut_button_->Render(),
    });
}

ftxui::Element FilesModalContent::RenderConfirmOverlay() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto horizontal_padding = [](Element element) {
        return hbox({text(" "), std::move(element), text(" ")});
    };
    Elements rows = {
        horizontal_padding(
            paragraph(pending_operation_message_) | color(theme.modal_input_fg)),
    };

    // Show item list for delete operations: name + type on each line.
    if (pending_operation_ == PendingFileOperation::DeleteItems &&
        !pending_delete_entries_.empty()) {
        rows.push_back(text(""));
        for (const auto& entry : pending_delete_entries_) {
            std::string type_label;
            switch (entry.type) {
                case FileEntryType::Directory:
                    type_label = "[DIR]";
                    break;
                case FileEntryType::File:
                    type_label = "[FILE]";
                    break;
                case FileEntryType::Symlink:
                    type_label = "[LINK]";
                    break;
                case FileEntryType::Other:
                default:
                    type_label = "[OTHER]";
                    break;
            }
            rows.push_back(horizontal_padding(
                text("  " + type_label + " " +
                     FileManager::PathToUtf8(entry.path.filename())) |
                color(theme.modal_input_fg)));
        }
    }

    if (PendingOperationNeedsInput()) {
        rows.push_back(text(""));
        rows.push_back(horizontal_padding(
            text(pending_operation_input_label_ + ":") | color(theme.modal_accent)));
        rows.push_back(horizontal_padding(operation_input_->Render() |
            color(theme.modal_text_color) |
            bgcolor(theme.modal_background) |
            size(WIDTH, EQUAL, 42)));
        rows.push_back(text(""));
    }

    rows.push_back(horizontal_padding(hbox({
        confirm_yes_button_->Render(),
        text(" "),
        confirm_cancel_button_->Render(),
    })));
    return RenderFileOperationPopup(theme, text(" Confirm " + PendingOperationActionLabel() + " "),
        operation_close_button_->Render(), vbox(std::move(rows)), 44, 100);
}

ftxui::Element FilesModalContent::RenderEntryList() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    entry_boxes_.assign(0, {});

    Elements rows;

    if (entries_.empty()) {
        rows.push_back(text("  No files or directories.") | color(theme.modal_text_color));
    } else {
        EnsureSelectionVisible();
        const int end = std::min(
            static_cast<int>(entries_.size()),
            scroll_offset_ + kVisibleEntryRows);
        entry_boxes_.assign(static_cast<size_t>(end - scroll_offset_), {});
        for (int index = scroll_offset_; index < end; ++index) {
            const FileEntry& entry = entries_[static_cast<size_t>(index)];
            const size_t visible_index = static_cast<size_t>(index - scroll_offset_);
            const bool cursor_here = index == selected_entry_;
            const bool marked = IsEntryMarkedSelected(index);
            std::string marker = "  ";
            if (cursor_here && marked) {
                marker = ">*";
            } else if (cursor_here) {
                marker = "> ";
            } else if (marked) {
                marker = " *";
            }

            Element row = hbox({
                text(marker),
                text(FileTypeLabel(entry.type)) | size(WIDTH, EQUAL, 6),
                text(FormatEntryName(entry, kEntryNameWidth)) |
                    size(WIDTH, EQUAL, kEntryNameWidth),
                text(FormatSize(entry)) | size(WIDTH, EQUAL, kEntrySizeWidth),
                text(TrimForDisplay(FormatModifiedTime(entry), kEntryDateWidth)) |
                    size(WIDTH, EQUAL, kEntryDateWidth),
            }) | reflect(entry_boxes_[visible_index]);

            if (cursor_here) {
                row = row |
                    bgcolor(theme.modal_selected_item_bg) |
                    color(theme.modal_selected_item_fg) |
                    bold;
            } else if (marked) {
                row = row |
                    bgcolor(theme.modal_input_bg) |
                    color(theme.modal_text_color) |
                    bold;
            } else {
                row = row | color(theme.modal_text_color);
            }
            rows.push_back(row);
        }
    }

    while (static_cast<int>(rows.size()) < kVisibleEntryRows) {
        rows.push_back(text(""));
    }

    return vbox(std::move(rows)) |
        size(HEIGHT, EQUAL, kVisibleEntryRows) |
        frame;
}

ftxui::Element FilesModalContent::RenderSelectionSummary() const {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    std::string text_value = "No selection";
    if (!entries_.empty()) {
        const int safe_index = std::clamp(
            selected_entry_,
            0,
            static_cast<int>(entries_.size()) - 1);
        const FileEntry& entry = entries_[static_cast<size_t>(safe_index)];
        const size_t marked_count = SortedSelectedIndices().size();
        if (marked_count > 0) {
            text_value = "Selected " + std::to_string(marked_count) +
                " item(s), cursor: " + FileManager::PathToUtf8(entry.path);
        } else {
            text_value = "Selected: " + FileManager::PathToUtf8(entry.path);
        }
    }
    const std::string range = entries_.empty()
        ? "0/0"
        : std::to_string(selected_entry_ + 1) + "/" + std::to_string(entries_.size());
    return hbox({
        text(" " + TrimForDisplay(text_value, 92)) |
            dim |
            color(theme.modal_text_color),
        filler(),
        text(" " + range + " ") |
            dim |
            color(theme.modal_text_color),
    });
}

ftxui::Element FilesModalContent::RenderStatusSummary() const {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const std::string prefix = status_is_error_ ? "Error: " : "Status: ";
    Element line = text(" " + TrimForDisplay(prefix + status_, 118));
    if (status_is_error_) {
        line = line | color(Color::Red) | bold;
    } else {
        line = line | dim | color(theme.modal_text_color);
    }
    return line;
}

ftxui::Element FilesModalContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements rows = {
        RenderHeaderRow(),
        text(""),
        text(""),
        separator() | color(theme.modal_border),
        RenderPathInput(),
    };
    if (IsSaveLikeMode()) {
        rows.push_back(RenderFileNameInput());
    }
    rows.push_back(text(""));
    rows.push_back(file_list_component_->Render());
    rows.push_back(RenderSelectionSummary());
    rows.push_back(separator() | color(theme.modal_border));
    rows.push_back(RenderStatusSummary());
    rows.push_back(text(""));
    rows.push_back(RenderOperationButtons());
    rows.push_back(text("") | size(HEIGHT, EQUAL, 2));

    Element body = vbox(std::move(rows)) |
        bgcolor(theme.modal_background) |
        color(theme.modal_text_color) |
        reflect(content_box_);
    if (context_menu_ && context_menu_->IsOpen()) {
        const ModalSizePreference preference = GetModalSizePreference();
        const int viewport_width = preference.width > 0
            ? preference.width - 2
            : std::max(1, content_box_.x_max - content_box_.x_min + 1);
        const int viewport_height = preference.height > 0
            ? preference.height - 3
            : std::max(1, content_box_.y_max - content_box_.y_min + 1);
        return dbox({
            body,
            context_menu_->RenderIn({viewport_width, viewport_height}),
        });
    }
    if (!HasPendingOperation()) {
        return body;
    }
    return CenterFileOperationPopup(std::move(body), RenderConfirmOverlay());
}

ModalSizePreference FilesModalContent::GetModalSizePreference() const {
    if (mode_ == FilesModalMode::ExportSheetCsv) {
        const auto terminal = ftxui::Terminal::Size();
        return {std::min(128, terminal.dimx), std::min(37, terminal.dimy)};
    }
    return {128, IsSaveLikeMode() ? 37 : 34};
}

std::string FilesModalContent::ModeTitle() const {
    switch (mode_) {
        case FilesModalMode::SendConnectFile:
            return "Send File";
        case FilesModalMode::Open:
            return "Open";
        case FilesModalMode::SaveAs:
            return "Save As";
        case FilesModalMode::ExportSheetCsv:
            return "Export Sheet as CSV";
        case FilesModalMode::Import:
            return "Import";
        case FilesModalMode::ImportCsv:
            return "Import CSV as Sheet";
        case FilesModalMode::ImportActions:
            return "Import Actions";
        case FilesModalMode::ImportNotesMarkdown:
            return "Import Markdown into Notes";
        case FilesModalMode::OpenFolder:
            return "Open Folder";
        case FilesModalMode::SelectDirectory:
            return "Add Project";
        case FilesModalMode::None:
            break;
    }
    return "Files";
}

std::string FilesModalContent::FooterActionLabel(FilesModalMode mode) const {
    switch (mode) {
        case FilesModalMode::SendConnectFile:
            return "Send File";
        case FilesModalMode::Open:
            return "Open File";
        case FilesModalMode::SaveAs:
            return "Save As";
        case FilesModalMode::ExportSheetCsv:
            return "Export CSV";
        case FilesModalMode::Import:
            return "Import";
        case FilesModalMode::ImportCsv:
            return "Import Sheet";
        case FilesModalMode::ImportActions:
        case FilesModalMode::ImportNotesMarkdown:
            return "Import";
        case FilesModalMode::OpenFolder:
            return "Open Folder";
        case FilesModalMode::SelectDirectory:
            return "Add Project";
        case FilesModalMode::None:
            break;
    }
    return "Confirm";
}

std::string FilesModalContent::FormatCurrentDirectory() const {
    if (current_directory_.empty()) {
        return FileManager::PathToUtf8(std::filesystem::current_path());
    }
    return FileManager::PathToUtf8(current_directory_);
}

std::string FilesModalContent::FormatEntryName(const FileEntry& entry, size_t width) const {
    std::string name;
    if (IsParentEntry(entry)) {
        name = "../";
    } else if (entry.type == FileEntryType::Directory) {
        name = entry.name + "/";
    } else {
        name = entry.name;
    }
    return TrimForDisplay(name, width);
}

std::string FilesModalContent::FormatSize(const FileEntry& entry) const {
    if (entry.type == FileEntryType::Directory) {
        return "<DIR>";
    }
    if (entry.type == FileEntryType::Symlink) {
        return "<LINK>";
    }
    if (entry.type != FileEntryType::File) {
        return "";
    }
    static constexpr const char* units[] = {"B", "Kb", "Mb", "Gb", "Tb"};
    double value = static_cast<double>(entry.size);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    std::ostringstream output;
    if (unit == 0) {
        output << entry.size << " " << units[unit];
    } else {
        output << std::fixed << std::setprecision(1) << value << " " << units[unit];
    }
    return output.str();
}

std::string FilesModalContent::TrimForDisplay(const std::string& text, size_t max_size) const {
    if (text.size() <= max_size) {
        return text;
    }
    if (max_size <= 3) {
        return text.substr(0, max_size);
    }
    return text.substr(0, max_size - 3) + "...";
}

std::string FilesModalContent::SuggestedFileNameFromPath(
    const std::filesystem::path& path) const {
    return FileManager::PathToUtf8(path.filename());
}
