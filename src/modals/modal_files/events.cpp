bool FilesModalContent::HandleEvent(ftxui::Event event) {
    if (context_menu_ && context_menu_->IsOpen()) {
        const bool menu_was_open = true;
        const bool handled = context_menu_->OnEvent(event);
        if (!context_menu_->IsOpen() && !HasPendingOperation()) {
            operation_layer_index_ = 0;
            if (entry_list_component_) {
                entry_list_component_->TakeFocus();
            }
        }
        return handled || menu_was_open;
    }

    if (!HasPendingOperation() && event.is_mouse() &&
        event.mouse().button == ftxui::Mouse::Right &&
        event.mouse().motion == ftxui::Mouse::Pressed) {
        if (HandleFavoriteMouseEvent(event) || HandleEntryMouseEvent(event)) {
            return true;
        }
    }

    if (operation_input_ && operation_input_->Focused()) {
        if (event == ftxui::Event::Return || event.input() == "\x0A") {
            ConfirmPendingOperation();
            return true;
        }
        if (IsEscapeEvent(event)) {
            CancelPendingOperation();
            SetStatus("Operation canceled.");
            return true;
        }
        return false;
    }

    if (path_input_ && path_input_->Focused()) {
        if (event == ftxui::Event::Return || event.input() == "\x0A") {
            LoadPathFromInput();
            return true;
        }
        return false;
    }

    if (file_name_input_ && file_name_input_->Focused()) {
        if (event == ftxui::Event::Return || event.input() == "\x0A") {
            ConfirmSelected();
            return true;
        }
        return false;
    }

    if (HasPendingOperation()) {
        if (event == ftxui::Event::Return || event.input() == "\x0A") {
            ConfirmPendingOperation();
            return true;
        }
        if (IsEscapeEvent(event)) {
            CancelPendingOperation();
            SetStatus("Operation canceled.");
            return true;
        }
        // Confirmation is modal: do not allow navigation or file actions
        // behind the popup until it is confirmed or cancelled.
        return true;
    }

    if (IsShiftArrowDownEvent(event)) {
        MoveSelectionWithRange(1);
        return true;
    }
    if (IsShiftArrowUpEvent(event)) {
        MoveSelectionWithRange(-1);
        return true;
    }
    if (event == ftxui::Event::ArrowDown) {
        MoveSelection(1);
        return true;
    }
    if (event == ftxui::Event::ArrowUp) {
        MoveSelection(-1);
        return true;
    }
    if (event == ftxui::Event::PageDown) {
        MoveSelection(visible_entry_rows_);
        return true;
    }
    if (event == ftxui::Event::PageUp) {
        MoveSelection(-visible_entry_rows_);
        return true;
    }
    if (event.input() == " ") {
        ToggleEntrySelection(selected_entry_);
        return true;
    }
    if (event == ftxui::Event::Return || event.input() == "\x0A") {
        ActivateSelected(false);
        return true;
    }
    if (IsBackspaceEvent(event)) {
        NavigateUp();
        return true;
    }
    if (event.input() == "r" || event.input() == "R") {
        Refresh();
        return true;
    }

    if (HandleFavoriteMouseEvent(event)) {
        return true;
    }
    return HandleEntryMouseEvent(event);
}

bool FilesModalContent::HandleEntryMouseEvent(ftxui::Event event) {
    if (!event.is_mouse()) {
        return false;
    }

    const ftxui::Mouse& mouse = event.mouse();
    if (mouse.button == ftxui::Mouse::Right &&
        mouse.motion == ftxui::Mouse::Pressed) {
        for (size_t visible_index = 0; visible_index < entry_boxes_.size(); ++visible_index) {
            if (!entry_boxes_[visible_index].Contain(mouse.x, mouse.y)) {
                continue;
            }
            const int entry_index = scroll_offset_ + static_cast<int>(visible_index);
            OpenEntryContextMenu(entry_index, mouse.x, mouse.y);
            return true;
        }
        return false;
    }

    if (mouse.button != ftxui::Mouse::Left || mouse.motion != ftxui::Mouse::Pressed) {
        return false;
    }

    for (size_t visible_index = 0; visible_index < entry_boxes_.size(); ++visible_index) {
        if (!entry_boxes_[visible_index].Contain(mouse.x, mouse.y)) {
            continue;
        }

        const int entry_index = scroll_offset_ + static_cast<int>(visible_index);
        if (entry_index < 0 || entry_index >= static_cast<int>(entries_.size())) {
            return false;
        }

        if (mouse.shift) {
            SelectRangeTo(entry_index);
            last_clicked_entry_ = -1;
            return true;
        }
        if (mouse.control) {
            ToggleEntrySelection(entry_index);
            last_clicked_entry_ = -1;
            return true;
        }

        ClearSelectionMarks();
        SelectEntry(entry_index);
        selection_anchor_ = entry_index;

        const auto now = std::chrono::steady_clock::now();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - last_entry_click_time_).count();
        const bool is_double_click =
            last_clicked_entry_ == entry_index &&
            elapsed_ms >= kMinDoubleClickMs &&
            elapsed_ms <= kMaxDoubleClickMs;

        last_entry_click_time_ = now;
        last_clicked_entry_ = entry_index;

        if (is_double_click) {
            ActivateSelected(true);
            last_clicked_entry_ = -1;
        }
        return true;
    }
    return false;
}

void FilesModalContent::OpenEntryContextMenu(
    int entry_index, int mouse_x, int mouse_y) {
    if (!context_menu_ || entry_index < 0 ||
        entry_index >= static_cast<int>(entries_.size())) {
        return;
    }

    ClearSelectionMarks();
    SelectEntry(entry_index);
    last_clicked_entry_ = -1;
    const FileEntry& entry = entries_[static_cast<size_t>(entry_index)];
    context_target_path_ = entry.path;
    context_target_is_directory_ = entry.type == FileEntryType::Directory;
    const bool can_modify = !IsParentEntry(entry) && file_manager_ != nullptr;

    std::vector<ContextMenuComponent::Item> items = {
        {"copy_path", "Copy Path"},
        {{}, ""},
        {"rename", "Rename", can_modify},
        {"delete", "Delete", can_modify},
        {{}, ""},
        {"copy", "Copy", can_modify},
        {"cut", "Cut", can_modify},
        {"paste", "Paste", file_manager_ && file_manager_->CanPaste()},
    };
    if (split_view_) {
        const std::string direction = right_active_ ? " left" : " right";
        const bool can_transfer = can_modify && !SameDirectory(current_directory_, other_panel_.directory);
        items.push_back({{}, ""});
        items.push_back({"copy_across", "Copy" + direction, can_transfer});
        items.push_back({"move_across", "Move" + direction, can_transfer});
    }
    if (context_target_is_directory_) {
        items.insert(items.begin(), {"open_new_tab", "Open in new tab"});
        items.push_back({{}, ""});
        items.push_back({"add_favorite", "Add to Favorite"});
    }

    const int content_x = content_box_.x_max >= content_box_.x_min
        ? content_box_.x_min
        : 0;
    const int content_y = content_box_.y_max >= content_box_.y_min
        ? content_box_.y_min
        : 0;
    context_menu_->Open(mouse_x - content_x, mouse_y - content_y, std::move(items));
    operation_layer_index_ = 2;
    context_menu_->TakeFocus();
}

void FilesModalContent::ExecuteContextMenuCommand(const std::string& command) {
    if (command.rfind("tab_", 0) == 0) {
        auto path = tabs_.at(menu_tab_).path;
        if (command == "tab_close") CloseTab(menu_tab_);
        else if (command == "tab_left" || command == "tab_right") {
            const int other = menu_tab_ + (command == "tab_left" ? -1 : 1);
            if (other >= 0 && other < static_cast<int>(tabs_.size()))
            {
                std::swap(tabs_[other], tabs_[menu_tab_]);
                if (active_tab_ == other) active_tab_ = menu_tab_;
                else if (active_tab_ == menu_tab_) active_tab_ = other;
            }
            reveal_tab_ = true;
        } else if (on_copy_path_) {
            if (command == "tab_name" && !path.filename().empty()) path = path.filename();
            if (!on_copy_path_(FileManager::PathToUtf8(path))) SetStatus("Copy failed.", true);
        }
        return;
    }
    const std::filesystem::path target = context_target_path_;
    const bool target_is_directory = context_target_is_directory_;
    operation_layer_index_ = 0;
    if (entry_list_component_) {
        entry_list_component_->TakeFocus();
    }

    if (split_view_ && (command == "copy_across" || command == "move_across")) {
        const bool move = command == "move_across";
        StartConfirmOperation(move ? PendingFileOperation::MoveAcross : PendingFileOperation::CopyAcross,
            std::string(move ? "Move " : "Copy ") + FileManager::PathToUtf8(target.filename()) +
            " to " + FileManager::PathToUtf8(other_panel_.directory) + "?");
        pending_operation_paths_ = {target, other_panel_.directory};
        return;
    }
    if (command == "open_new_tab" && target_is_directory) {
        LoadDirectory(target, static_cast<int>(tabs_.size()));
    } else if (command == "copy_path") {
        const std::string path_text = FileManager::BuildPathText({target});
        if (path_text.empty()) {
            SetStatus("Nothing to copy.", true);
        } else if (!on_copy_path_ || !on_copy_path_(path_text)) {
            SetStatus("Could not copy path to the system clipboard.", true);
            if (on_operation_notification_) {
                on_operation_notification_(NotificationType::Error, "Could not copy path.");
            }
        } else {
            SetStatus("Copied path text.");
            if (on_operation_notification_) {
                on_operation_notification_(NotificationType::Success, "Path copied.");
            }
        }
    } else if (command == "rename") {
        StartRenameOperation();
    } else if (command == "delete") {
        StartDeleteOperation();
    } else if (command == "copy") {
        StartCopyOperation();
    } else if (command == "cut") {
        StartCutOperation();
    } else if (command == "paste") {
        StartPasteOperation(target_is_directory ? target : current_directory_);
    } else if (command == "add_favorite" && target_is_directory) {
        AddDirectoryToFavorites(target);
    }

    context_target_path_.clear();
    context_target_is_directory_ = false;
}

bool FilesModalContent::HandleFavoriteMouseEvent(ftxui::Event event) {
    if (!event.is_mouse()) {
        return false;
    }
    const ftxui::Mouse& mouse = event.mouse();
    if (mouse.button != ftxui::Mouse::Left || mouse.motion != ftxui::Mouse::Pressed) {
        return false;
    }

    for (size_t index = 0; index < favorite_remove_boxes_.size(); ++index) {
        if (favorite_remove_boxes_[index].Contain(mouse.x, mouse.y)) {
            if (index < favorite_directories_.size()) {
                RemoveFavoriteDirectory(favorite_directories_[index]);
                return true;
            }
        }
    }

    for (size_t index = 0; index < favorite_boxes_.size(); ++index) {
        if (favorite_boxes_[index].Contain(mouse.x, mouse.y)) {
            if (index < favorite_directories_.size()) {
                LoadShortcutDirectory(favorite_directories_[index]);
                return true;
            }
        }
    }
    return false;
}

bool FilesModalContent::IsBackspaceEvent(const ftxui::Event& event) const {
    const std::string input = event.input();
    return event == ftxui::Event::Backspace || input == "\x7f" || input == "\b";
}

bool FilesModalContent::IsEscapeEvent(const ftxui::Event& event) const {
    return event.input() == "\x1B";
}

bool FilesModalContent::IsShiftArrowUpEvent(const ftxui::Event& event) const {
    const std::string input = event.input();
    return input == "\x1B[1;2A" || input == "\x1B[1;6A";
}

bool FilesModalContent::IsShiftArrowDownEvent(const ftxui::Event& event) const {
    const std::string input = event.input();
    return input == "\x1B[1;2B" || input == "\x1B[1;6B";
}

void FilesModalContent::CloseTab(int index) {
    if (index == active_tab_) {
        if (tabs_.size() == 1) {
            LoadDirectory(FileManager::UserHomeDirectory());
            return;
        }
        const int next = index == 0 ? 1 : index - 1;
        LoadDirectory(tabs_[next].path, next);
        if (active_tab_ != next) return;
    }
    if (index < active_tab_) --active_tab_;
    tabs_.erase(tabs_.begin() + index);
    reveal_tab_ = true;
}

bool FilesModalContent::HandleBrowserMouse(ftxui::Event event) {
    using namespace ftxui;
    const auto mouse = event.mouse();
    if (split_view_ && scrollbar_grab_row_ < 0 &&
        other_panel_.list.Contain(mouse.x, mouse.y) &&
        (mouse.motion == Mouse::Pressed || mouse.button == Mouse::WheelDown || mouse.button == Mouse::WheelUp)) {
        ActivateOtherPanel();
    }
    if (split_view_ && list_box_.Contain(mouse.x, mouse.y) &&
        HandleEntryMouseEvent(event)) {
        if (!HasOpenContextMenu()) entry_list_component_->TakeFocus();
        return true;
    }
    const int limit = static_cast<int>(entries_.size()) - visible_entry_rows_;
    const ScrollbarMetrics bar(visible_entry_rows_, static_cast<int>(entries_.size()), scroll_offset_);
    if (scrollbar_grab_row_ >= 0 && mouse.motion == Mouse::Released) {
        scrollbar_grab_row_ = -1;
        return true;
    }
    const int row = mouse.y - scrollbar_.y_min;
    if (limit > 0 && mouse.motion == Mouse::Pressed && mouse.button == Mouse::Left &&
        scrollbar_.Contain(mouse.x, mouse.y)) {
        const int within = row - bar.thumb_start;
        if (within >= 0 && within < bar.thumb_length) {
            scrollbar_grab_row_ = within;
            return true;
        }
        scrollbar_grab_row_ = bar.thumb_length / 2;
    } else if (scrollbar_grab_row_ < 0 || mouse.motion != Mouse::Moved) {
        if (list_box_.Contain(mouse.x, mouse.y) && limit > 0 &&
            (mouse.button == Mouse::WheelDown || mouse.button == Mouse::WheelUp)) {
            scroll_offset_ = std::clamp(scroll_offset_ + (mouse.button == Mouse::WheelDown ? 3 : -3), 0, limit);
            return true;
        }
        return HandleTabMouse(event);
    }
    scroll_offset_ = bar.OffsetForThumb(std::clamp(row - scrollbar_grab_row_, 0, bar.Travel()));
    return true;
}

bool FilesModalContent::HandleTabMouse(ftxui::Event event) {
    using namespace ftxui;
    const auto mouse = event.mouse();
    if (mouse.motion != Mouse::Pressed || (mouse.button != Mouse::Left && mouse.button != Mouse::Right))
        return false;
    const int count = static_cast<int>(tabs_.size());
    if (count > visible_tabs_ && mouse.button == Mouse::Left) {
        if (previous_tabs_.Contain(mouse.x, mouse.y)) {
            first_tab_ = std::max(0, first_tab_ - 1);
            return true;
        }
        if (next_tabs_.Contain(mouse.x, mouse.y)) {
            first_tab_ = std::min(count - visible_tabs_, first_tab_ + 1);
            return true;
        }
    }
    for (int i = first_tab_; i < std::min(count, first_tab_ + visible_tabs_); ++i) {
        const auto& tab = tabs_[i];
        bool close = tab.close.Contain(mouse.x, mouse.y);
        if (!close && !tab.label.Contain(mouse.x, mouse.y)) continue;
        if (mouse.button == Mouse::Right) {
            menu_tab_ = i;
            context_menu_->Open(mouse.x - content_box_.x_min, mouse.y - content_box_.y_min,
                {{"tab_close", "Close"}, {"tab_name", "Copy name"}, {"tab_path", "Copy full path"},
                 {"tab_left", "Move left", i > 0}, {"tab_right", "Move right", i + 1 < count}});
            operation_layer_index_ = 2;
            context_menu_->TakeFocus();
        } else if (close) CloseTab(i);
        else LoadDirectory(tab.path, i);
        return true;
    }
    return false;
}

void FilesModalContent::ActivateOtherPanel() {
    auto& panel = other_panel_;
    std::swap(panel.directory, current_directory_);
    std::swap(panel.entries, entries_);
    std::swap(panel.tabs, tabs_);
    std::swap(panel.marks, selected_indices_);
    std::swap(panel.boxes, entry_boxes_);
    std::swap(panel.list, list_box_);
    std::swap(panel.scrollbar, scrollbar_);
    std::swap(panel.selected, selected_entry_);
    std::swap(panel.offset, scroll_offset_);
    std::swap(panel.anchor, selection_anchor_);
    std::swap(panel.active_tab, active_tab_);
    std::swap(panel.first_tab, first_tab_);
    std::swap(panel.sort, sort_column_);
    std::swap(panel.ascending, sort_ascending_);
    right_active_ = !right_active_;
    path_input_value_ = FileManager::PathToUtf8(current_directory_);
    path_input_cursor_ = static_cast<int>(path_input_value_.size());
    *path_input_selection_ = {};
    last_clicked_entry_ = -1;
    reveal_tab_ = true;
}
