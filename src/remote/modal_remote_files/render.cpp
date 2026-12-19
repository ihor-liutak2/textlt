ModalSizePreference RemoteFilesModalContent::GetModalSizePreference() const {
    const auto terminal = ftxui::Terminal::Size();
    return {
        std::min(168, terminal.dimx - (terminal.dimx >= 84 ? 4 : 0)),
        std::min(44, terminal.dimy - (terminal.dimy >= 26 ? 2 : 0)),
    };
}

class RemoteFilesModalContent::PanelEntries final : public ftxui::Node {
public:
    PanelEntries(RemoteFilesModalContent& content, PanelSide side, const Theme& theme)
        : content_(content), side_(side), theme_(theme) {}

    void ComputeRequirement() override { requirement_.min_y = 2; }

    void SetBox(ftxui::Box box) override {
        using namespace ftxui;
        Node::SetBox(box);
        children_.clear();

        auto& panel = content_.Panel(side_);
        panel.visible_rows = 0;
        panel.scrollbar_box = {1, 0, 1, 0};
        if (box.IsEmpty()) {
            panel.scrollbar_drag.reset();
            return;
        }

        const int width = BoxWidth(box);
        const bool show_details = width >= kDetailsMinPanelWidth;
        const int name_width = std::max(0, width - kNamePrefixWidth -
            (show_details ? kTypeWidth + kSizeWidth : 0));
        const int widest_name = panel.entries.empty() ? 0 : panel.widest_name;
        const bool show_scrollbar = name_width > 0 && widest_name > name_width && box.y_max > box.y_min;
        panel.visible_rows = box.y_max - box.y_min + (show_scrollbar ? 0 : 1);
        if (show_scrollbar) {
            panel.scrollbar_box = {box.x_min + kNamePrefixWidth, box.x_min + kNamePrefixWidth + name_width - 1,
                box.y_max, box.y_max};
        }

        content_.SelectEntry(side_, panel.selected);
        panel.name_scroll_offset = std::clamp(panel.name_scroll_offset, 0,
            show_scrollbar ? widest_name - name_width : 0);
        const ScrollbarMetrics bar(name_width, widest_name, panel.name_scroll_offset);

        for (int row = 0; row < panel.visible_rows; ++row) {
            const auto index = static_cast<size_t>(panel.scroll_offset + row);
            if (index < panel.entries.size()) {
                AddRow(content_.RenderEntryRow(side_, index, show_details, name_width),
                    {box.x_min, box.x_max, box.y_min + row, box.y_min + row});
            }
        }

        if (!show_scrollbar) {
            panel.scrollbar_drag.reset();
        }
        if (show_scrollbar) {
            const auto track = [this](int length, bool thumb = false) {
                std::string line;
                for (int col = 0; col < length; ++col) {
                    line += thumb ? "━" : "─";
                }
                return text(std::move(line)) | color(thumb ? theme_.modal_accent : theme_.modal_border);
            };
            AddRow(hbox({
                track(bar.thumb_start),
                track(bar.thumb_length, true),
                track(bar.length - bar.thumb_start - bar.thumb_length),
            }), panel.scrollbar_box);
        }
    }

private:
    void AddRow(ftxui::Element row, ftxui::Box box) {
        row->ComputeRequirement();
        row->SetBox(box);
        children_.push_back(std::move(row));
    }

    RemoteFilesModalContent& content_;
    PanelSide side_;
    Theme theme_;
};

ftxui::Element RemoteFilesModalContent::Render() {
    using namespace ftxui;
    ApplyDirectoryTransferCompletion();
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const std::string connection_label = CurrentConnectionLabel(connections_, selected_connection_);

    if (local_list_component_->Focused() || local_path_input_->Focused()) {
        active_panel_ = PanelSide::Local;
    } else if (remote_list_component_->Focused() || remote_path_input_->Focused()) {
        active_panel_ = PanelSide::Remote;
    }
    const int pane_width = std::max(2, GetModalSizePreference().width - 3);
    const int left_width = pane_width / 2;
    const int right_width = pane_width - left_width;
    Element body = vbox({
        hbox({
            text(" " + TrimForDisplay(connection_label, 36)) | bold | xflex_shrink,
            text(connections_.empty() ? "" : (remote_provider_ ? "  Connected" : "  Disconnected")) | dim,
            filler(),
            refresh_button_->Render(), text(" "),
            connections_.empty() ? emptyElement() : connection_button_->Render(),
        }),
        text(""),
        hbox({
            vbox({RenderPathRow(PanelSide::Local), local_list_component_->Render() |
                reflect(local_panel_.bounds) | yflex_grow}) | size(WIDTH, EQUAL, left_width),
            separator() | color(theme.modal_border),
            vbox({RenderPathRow(PanelSide::Remote), remote_list_component_->Render() |
                reflect(remote_panel_.bounds) | yflex_grow}) | size(WIDTH, EQUAL, right_width),
        }) | yflex_grow,
        RenderActions(),
    }) | bgcolor(theme.modal_background) | color(theme.modal_text_color) | reflect(body_box_);
    if (pending_operation_ != PendingOperation::None) {
        return CenterFileOperationPopup(std::move(body), RenderOperationPopup());
    }
    if (IsDirectoryTransferRunning()) {
        return dbox({std::move(body), RenderDirectoryTransferOverlay()});
    }
    if (more_menu_->IsOpen()) {
        const auto [width, height] = GetModalSizePreference();
        return dbox({std::move(body), more_menu_->RenderIn({width - 2, height - 2})});
    }
    return body;
}

ftxui::Element RemoteFilesModalContent::RenderDirectoryTransferOverlay() const {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    animation::RequestAnimationFrame();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - directory_transfer_started_).count();
    const int frame = static_cast<int>(elapsed / 100);
    const std::string label = directory_transfer_uploading_
        ? "Uploading folder..." : "Downloading folder...";
    return vbox({
        hbox({
            spinner(0, frame) | bold | color(theme.modal_accent),
            text("  " + label) | bold | color(theme.modal_text_color),
        }),
        text("The transfer is still running.") | dim | color(theme.modal_text_color),
    }) | border | bgcolor(theme.modal_background) | center;
}

ftxui::Element RemoteFilesModalContent::RenderPathRow(PanelSide side) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const bool active = side == active_panel_;
    const auto& input = side == PanelSide::Local ? local_path_input_ : remote_path_input_;
    return hbox({
        text(" " + Panel(side).title + ": ") | (active ? bold : dim) |
            color(active ? theme.modal_accent : theme.modal_text_color),
        input->Render() | xflex,
    });
}

ftxui::Element RemoteFilesModalContent::RenderPanel(PanelSide side) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const PanelState& panel = Panel(side);
    return vbox({
        panel.status.empty() ? emptyElement() :
            paragraph(" " + panel.status) |
                (panel.status_is_error ? color(theme.button_danger) : dim),
        std::make_shared<PanelEntries>(*this, side, theme) | yflex_grow,
    });
}

ftxui::Element RemoteFilesModalContent::RenderEntryRow(
    PanelSide side, size_t index, bool show_details, int name_width) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    PanelState& panel = Panel(side);
    const RemoteEntry& entry = panel.entries[index];
    const bool selected = static_cast<int>(index) == panel.selected;
    const std::string prefix = entry.type == RemoteEntryType::Directory ? "[D] " : "    ";

    Elements columns{
        text(" " + prefix) | bold | size(WIDTH, EQUAL, kNamePrefixWidth),
        hbox({
            text(VisibleLabel(entry.name, panel.name_scroll_offset, name_width)) | (selected ? bold : nothing),
            filler(),
        }) | size(WIDTH, EQUAL, name_width),
    };
    if (show_details) {
        columns.push_back(text(EntryTypeLabel(entry.type)) | dim | size(WIDTH, EQUAL, kTypeWidth));
        columns.push_back(text(EntrySizeLabel(entry)) | dim | size(WIDTH, EQUAL, kSizeWidth));
    }
    Element row = hbox(std::move(columns)) | reflect(panel.boxes[index]);

    if (selected && side == active_panel_) {
        row = row |
            bgcolor(theme.modal_selected_item_bg) |
            color(theme.modal_selected_item_fg);
    } else if (selected) {
        row = row | underlined | color(theme.modal_text_color);
    } else {
        row = row | color(theme.modal_text_color);
    }
    return row;
}

ftxui::Element RemoteFilesModalContent::RenderOperationPopup() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto [modal_width, modal_height] = GetModalSizePreference();
    const int width = std::max(1, std::min(72, modal_width - 6));
    const int line_width = std::max(1, width - 4);
    const auto pad = [](Element element) {
        return hbox({text(" "), std::move(element), text(" ")});
    };
    const bool details = pending_operation_ == PendingOperation::ErrorDetails;
    std::string title;
    Elements rows;
    switch (pending_operation_) {
        case PendingOperation::Rename: title = "Rename"; break;
        case PendingOperation::MakeDirectory: title = "New Folder"; break;
        case PendingOperation::Delete: title = "Confirm Delete"; break;
        case PendingOperation::CopyToRemoteOverwrite:
        case PendingOperation::CopyToLocalOverwrite:
            title = "Confirm Overwrite";
            break;
        case PendingOperation::ClearCache:
            title = "Confirm Clear Cache";
            rows.push_back(pad(paragraph(
                "Remove cached local copies? Remote originals are not affected. "
                "Saved edits that have not been synced may be lost.")));
            break;
        case PendingOperation::ErrorDetails: {
            title = "Last Error";
            std::istringstream lines(error_details_);
            std::string line;
            const int max_rows = std::clamp(modal_height - 10, 1, 12);
            for (int row = 0; row < max_rows && std::getline(lines, line); ++row) {
                rows.push_back(pad(text(TrimForDisplay(line, line_width))));
            }
            rows.push_back(pad(text("Copy Error copies the full diagnostic.") | dim));
            break;
        }
        default: break;
    }
    const bool needs_text_input = pending_operation_ == PendingOperation::Rename ||
        pending_operation_ == PendingOperation::MakeDirectory;
    if (PendingNeedsInput()) {
        const auto target = Panel(pending_panel_).title + ": " + pending_path_;
        const auto segments = utils::BuildUtf8WrapSegmentsLimited(
            target, line_width, std::clamp(modal_height - 12, 1, 5));
        for (const auto& segment : segments) {
            const bool last_visible = &segment == &segments.back() && segment.end < target.size();
            rows.push_back(pad(text(last_visible
                ? TrimForDisplay(target.substr(segment.start), line_width)
                : target.substr(segment.start, segment.end - segment.start))));
        }
        if (!pending_source_details_.empty()) {
            rows.push_back(pad(paragraph(pending_source_details_)));
            rows.push_back(pad(paragraph(pending_target_details_)));
        }
        if (needs_text_input) {
            rows.push_back(text(""));
            rows.push_back(pad(text(pending_input_label_) | color(theme.modal_accent)));
            rows.push_back(pad(operation_input_->Render() | xflex));
        }
    }
    if (!pending_error_.empty()) {
        rows.push_back(pad(paragraph(pending_error_) | color(theme.button_danger)));
    }
    rows.push_back(pad(hbox({
        details ? copy_error_button_->Render() : confirm_button_->Render(),
        text(" "), cancel_button_->Render(),
    })));
    return RenderFileOperationPopup(theme, text(" " + title + " "),
        popup_close_button_->Render(), vbox(std::move(rows)), width, width);
}

ftxui::Element RemoteFilesModalContent::RenderActions() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements buttons{open_button_->Render()};
    if (remote_provider_) {
        buttons.push_back(copy_to_remote_button_->Render());
        buttons.push_back(copy_to_local_button_->Render());
    }
    buttons.push_back(more_button_->Render() | reflect(more_button_box_));
    if (last_cached_remote_index_ >= 0) {
        buttons.push_back(sync_opened_button_->Render());
        const auto& cached = cached_remote_files_[static_cast<size_t>(last_cached_remote_index_)];
        if (GetModalSizePreference().width >= 88) {
            buttons.push_back(text(TrimForDisplay(cached.remote_name, 28)) | dim | color(theme.modal_text_color));
        }
    }
    return flexbox(std::move(buttons), FlexboxConfig().SetGap(1, 0)) | xflex;
}
