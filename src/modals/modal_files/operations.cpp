void FilesModalContent::StartCreateDirectoryOperation() {
    StartNameOperation(
        PendingFileOperation::CreateDirectoryItem,
        "Directory name",
        "New Folder",
        "Create directory in current directory?");
}

void FilesModalContent::StartCreateFileOperation() {
    StartNameOperation(
        PendingFileOperation::CreateFileItem,
        "File name",
        "new_file.txt",
        "Create empty file in current directory?");
}

void FilesModalContent::StartDeleteOperation() {
    std::string error;
    const std::vector<std::filesystem::path> paths = SelectedOperationPaths(error);
    if (!error.empty()) {
        SetStatus(error, true);
        if (on_operation_notification_)
            on_operation_notification_(NotificationType::Warning, "Select an item first.");
        return;
    }

    // Collect FileEntry objects for display in the confirmation popup.
    pending_delete_entries_.clear();
    const std::vector<int> indices = SortedSelectedIndices();
    if (!indices.empty()) {
        for (int index : indices) {
            if (index < 0 || index >= static_cast<int>(entries_.size())) {
                continue;
            }
            const FileEntry& entry = entries_[static_cast<size_t>(index)];
            if (!IsParentEntry(entry)) {
                pending_delete_entries_.push_back(entry);
            }
        }
    }
    // Single-selection fallback: match the path against the entry list.
    if (pending_delete_entries_.empty() && !paths.empty()) {
        for (const auto& entry : entries_) {
            if (entry.path == paths.front() && !IsParentEntry(entry)) {
                pending_delete_entries_.push_back(entry);
                break;
            }
        }
    }

    StartConfirmOperation(
        PendingFileOperation::DeleteItems,
        "Delete the following " + std::to_string(paths.size()) + " item(s)?");
    pending_operation_paths_ = paths;
}

void FilesModalContent::StartRenameOperation() {
    std::string error;
    const std::vector<std::filesystem::path> paths = SelectedOperationPaths(error);
    if (!error.empty()) {
        SetStatus(error, true);
        return;
    }
    if (paths.size() != 1) {
        SetStatus("Rename works with exactly one selected item.", true);
        return;
    }

    StartNameOperation(
        PendingFileOperation::RenameItem,
        "New name",
        FileManager::PathToUtf8(paths.front().filename()),
        "Rename selected item?");
    pending_operation_paths_ = paths;
}

void FilesModalContent::StartCopyOperation() {
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }
    std::string error;
    const std::vector<std::filesystem::path> paths = SelectedOperationPaths(error);
    if (!error.empty()) {
        SetStatus(error, true);
        return;
    }
    if (!file_manager_->CopyItems(paths, error)) {
        SetStatus(error.empty() ? "Copy failed." : error, true);
        if (on_operation_notification_)
            on_operation_notification_(NotificationType::Error, "Could not prepare file copy.");
        return;
    }
    CancelPendingOperation();
    SetStatus("Copied " + std::to_string(paths.size()) + " item(s) to file clipboard.");
    if (on_operation_notification_)
        on_operation_notification_(NotificationType::Success, "Items ready to copy.");
}

void FilesModalContent::StartCutOperation() {
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }
    std::string error;
    const std::vector<std::filesystem::path> paths = SelectedOperationPaths(error);
    if (!error.empty()) {
        SetStatus(error, true);
        return;
    }
    if (!file_manager_->CutItems(paths, error)) {
        SetStatus(error.empty() ? "Cut failed." : error, true);
        if (on_operation_notification_)
            on_operation_notification_(NotificationType::Error, "Could not prepare file move.");
        return;
    }
    CancelPendingOperation();
    SetStatus("Cut " + std::to_string(paths.size()) + " item(s) to file clipboard.");
    if (on_operation_notification_)
        on_operation_notification_(NotificationType::Success, "Items ready to move.");
}

void FilesModalContent::StartPasteOperation(
    const std::filesystem::path& target_directory) {
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }
    if (!file_manager_->CanPaste()) {
        SetStatus("File clipboard is empty.", true);
        if (on_operation_notification_)
            on_operation_notification_(NotificationType::Warning, "File clipboard is empty.");
        return;
    }
    const size_t count = file_manager_->ClipboardSources().size();
    const std::filesystem::path destination =
        target_directory.empty() ? current_directory_ : target_directory;
    StartConfirmOperation(
        PendingFileOperation::PasteItems,
        "Paste " + std::to_string(count) + " item(s) into " +
            FileManager::PathToUtf8(destination) + "?");
    pending_operation_paths_ = {destination};
}

void FilesModalContent::StartNameOperation(
    PendingFileOperation operation,
    std::string label,
    std::string default_value,
    std::string message) {
    pending_operation_ = operation;
    pending_operation_input_label_ = std::move(label);
    pending_operation_input_value_ = std::move(default_value);
    pending_operation_input_cursor_ = static_cast<int>(pending_operation_input_value_.size());
    operation_input_selection_->all_selected = false;
    operation_input_selection_->last_click = {};
    pending_operation_paths_.clear();
    pending_operation_message_ = std::move(message);
    operation_layer_index_ = 1;
    status_is_error_ = false;
    status_ = "Confirm operation or cancel.";
    if (operation_input_) {
        operation_input_->TakeFocus();
    }
}

void FilesModalContent::StartConfirmOperation(
    PendingFileOperation operation,
    std::string message) {
    pending_operation_ = operation;
    pending_operation_input_label_.clear();
    pending_operation_input_value_.clear();
    pending_operation_input_cursor_ = 0;
    operation_input_selection_->all_selected = false;
    operation_input_selection_->last_click = {};
    pending_operation_paths_.clear();
    pending_operation_message_ = std::move(message);
    operation_layer_index_ = 1;
    status_is_error_ = false;
    status_ = "Confirm operation or cancel.";
    if (confirm_yes_button_) {
        confirm_yes_button_->TakeFocus();
    }
}

void FilesModalContent::CancelPendingOperation() {
    pending_operation_ = PendingFileOperation::None;
    operation_layer_index_ = 0;
    pending_operation_message_.clear();
    pending_operation_input_label_.clear();
    pending_operation_input_value_.clear();
    pending_operation_input_cursor_ = 0;
    pending_operation_paths_.clear();
    if (entry_list_component_) {
        entry_list_component_->TakeFocus();
    }
}

void FilesModalContent::ConfirmPendingOperation() {
    if (!HasPendingOperation()) {
        return;
    }
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }

    std::string error;
    switch (pending_operation_) {
        case PendingFileOperation::CreateDirectoryItem: {
            if (!FileManager::IsPlainName(pending_operation_input_value_)) {
                SetStatus("Enter only a directory name.", true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Warning, "Enter a valid folder name.");
                return;
            }
            const std::filesystem::path target = current_directory_ / FileManager::PathFromUtf8(pending_operation_input_value_);
            if (!file_manager_->CreateDirectoryItem(target, error)) {
                SetStatus(error.empty() ? "Create directory failed." : error, true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Error, "Could not create folder.");
                return;
            }
            CancelPendingOperation();
            Refresh();
            SetStatus("Directory created: " + FileManager::PathToUtf8(target.filename()));
            if (on_operation_notification_)
                on_operation_notification_(NotificationType::Success, "Folder created.");
            if (on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::CreateFileItem: {
            if (!FileManager::IsPlainName(pending_operation_input_value_)) {
                SetStatus("Enter only a file name.", true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Warning, "Enter a valid file name.");
                return;
            }
            const std::filesystem::path target = current_directory_ / FileManager::PathFromUtf8(pending_operation_input_value_);
            if (!file_manager_->CreateEmptyFile(target, error)) {
                SetStatus(error.empty() ? "Create file failed." : error, true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Error, "Could not create file.");
                return;
            }
            CancelPendingOperation();
            Refresh();
            SetStatus("File created: " + FileManager::PathToUtf8(target.filename()));
            if (on_operation_notification_)
                on_operation_notification_(NotificationType::Success, "File created.");
            if (on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::DeleteItems: {
            std::vector<std::filesystem::path> paths = pending_operation_paths_;
            if (paths.empty()) {
                paths = SelectedOperationPaths(error);
            }
            if (!error.empty()) {
                SetStatus(error, true);
                return;
            }
            if (!file_manager_->DeleteItems(paths, true, error)) {
                SetStatus(error.empty() ? "Delete failed." : error, true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Error, "Could not delete item.");
                return;
            }
            const size_t count = paths.size();
            CancelPendingOperation();
            Refresh();
            SetStatus("Deleted " + std::to_string(count) + " item(s).");
            if (on_operation_notification_)
                on_operation_notification_(NotificationType::Success, "File deleted.");
            if (on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::RenameItem: {
            std::vector<std::filesystem::path> paths = pending_operation_paths_;
            if (paths.empty()) {
                paths = SelectedOperationPaths(error);
            }
            if (!error.empty()) {
                SetStatus(error, true);
                return;
            }
            if (paths.size() != 1) {
                SetStatus("Rename works with exactly one selected item.", true);
                return;
            }
            std::filesystem::path destination;
            if (!file_manager_->RenameItem(
                    paths.front(),
                    pending_operation_input_value_,
                    destination,
                    error)) {
                SetStatus(error.empty() ? "Rename failed." : error, true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Error, "Could not rename item.");
                return;
            }
            CancelPendingOperation();
            Refresh();
            SetStatus("Renamed to: " + FileManager::PathToUtf8(destination.filename()));
            if (on_operation_notification_)
                on_operation_notification_(NotificationType::Success, "File renamed.");
            if (on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::CopyAcross:
        case PendingFileOperation::MoveAcross: {
            const bool move = pending_operation_ == PendingFileOperation::MoveAcross;
            const auto& source = pending_operation_paths_.at(0);
            const auto& destination = pending_operation_paths_.at(1);
            // Stage this transfer separately so it preserves the file clipboard.
            FileManager transfer;
            std::vector<std::filesystem::path> transferred;
            const bool staged = move ? transfer.CutItems({source}, error)
                                     : transfer.CopyItems({source}, error);
            const bool success = staged && transfer.PasteItems(destination, transferred, error);
            CancelPendingOperation();
            ActivateOtherPanel();
            Refresh();
            ActivateOtherPanel();
            Refresh();
            SetStatus(success ? (move ? "Item moved." : "Item copied.") : error, !success);
            if (success && on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::PasteItems: {
            std::vector<std::filesystem::path> pasted_paths;
            const std::filesystem::path destination = pending_operation_paths_.empty()
                ? current_directory_
                : pending_operation_paths_.front();
            if (!file_manager_->PasteItems(destination, pasted_paths, error)) {
                SetStatus(error.empty() ? "Paste failed." : error, true);
                if (on_operation_notification_)
                    on_operation_notification_(NotificationType::Error, "Could not paste file.");
                return;
            }
            const size_t count = pasted_paths.size();
            CancelPendingOperation();
            Refresh();
            SetStatus("Pasted " + std::to_string(count) + " item(s).");
            if (on_operation_notification_)
                on_operation_notification_(NotificationType::Success, "File pasted.");
            if (on_files_changed_) on_files_changed_();
            break;
        }
        case PendingFileOperation::ReplaceCsvExport: {
            const auto path = pending_operation_paths_.front();
            CancelPendingOperation();
            ConfirmPath(FilesModalMode::ExportSheetCsv, path);
            break;
        }
        case PendingFileOperation::None:
            break;
    }
}

bool FilesModalContent::HasPendingOperation() const {
    return pending_operation_ != PendingFileOperation::None;
}

bool FilesModalContent::PendingOperationNeedsInput() const {
    return pending_operation_ == PendingFileOperation::CreateDirectoryItem ||
        pending_operation_ == PendingFileOperation::CreateFileItem ||
        pending_operation_ == PendingFileOperation::RenameItem;
}

std::string FilesModalContent::PendingOperationActionLabel() const {
    switch (pending_operation_) {
        case PendingFileOperation::CreateDirectoryItem:
            return "Create Dir";
        case PendingFileOperation::CreateFileItem:
            return "Create File";
        case PendingFileOperation::DeleteItems:
            return "Delete";
        case PendingFileOperation::RenameItem:
            return "Rename";
        case PendingFileOperation::CopyAcross:
            return "Copy";
        case PendingFileOperation::MoveAcross:
            return "Move";
        case PendingFileOperation::PasteItems:
            return "Paste";
        case PendingFileOperation::ReplaceCsvExport:
            return "Replace";
        case PendingFileOperation::None:
            break;
    }
    return "Confirm";
}
