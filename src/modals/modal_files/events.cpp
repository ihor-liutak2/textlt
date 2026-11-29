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
        MoveSelection(kVisibleEntryRows);
        return true;
    }
    if (event == ftxui::Event::PageUp) {
        MoveSelection(-kVisibleEntryRows);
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
    if (mouse.button == ftxui::Mouse::WheelDown) {
        MoveSelection(3);
        return true;
    }
    if (mouse.button == ftxui::Mouse::WheelUp) {
        MoveSelection(-3);
        return true;
    }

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
    if (context_target_is_directory_) {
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
    const std::filesystem::path target = context_target_path_;
    const bool target_is_directory = context_target_is_directory_;
    operation_layer_index_ = 0;
    if (entry_list_component_) {
        entry_list_component_->TakeFocus();
    }

    if (command == "copy_path") {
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
