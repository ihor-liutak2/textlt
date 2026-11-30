void RemoteFilesModalContent::StartRename() {
    const RemoteEntry* entry = SelectedEntry(active_panel_);
    if (!entry || IsParentEntry(*entry)) {
        Warn("Select an item to rename.");
        return;
    }
    StartOperation(PendingOperation::Rename, active_panel_, entry->path);
    pending_input_label_ = "New name";
    pending_input_value_ = entry->name;
    pending_input_cursor_ = static_cast<int>(pending_input_value_.size());
    operation_input_->TakeFocus();
}

void RemoteFilesModalContent::StartMakeDirectory() {
    if (active_panel_ == PanelSide::Remote && !EnsureRemoteProvider()) return;
    StartOperation(PendingOperation::MakeDirectory, active_panel_, Panel(active_panel_).path);
    pending_input_label_ = "Directory name";
    pending_input_value_ = "New Folder";
    pending_input_cursor_ = static_cast<int>(pending_input_value_.size());
    operation_input_->TakeFocus();
}

void RemoteFilesModalContent::StartDelete() {
    const RemoteEntry* entry = SelectedEntry(active_panel_);
    if (!entry || IsParentEntry(*entry)) {
        Warn("Select an item to delete.");
        return;
    }
    StartOperation(PendingOperation::Delete, active_panel_, entry->path);
    pending_copy_entry_ = *entry;
    pending_input_label_ = "Type DELETE to confirm";
    operation_input_->TakeFocus();
}

void RemoteFilesModalContent::StartOperation(
    PendingOperation operation, PanelSide side, std::string path) {
    local_panel_.scrollbar_drag.reset();
    remote_panel_.scrollbar_drag.reset();
    pending_operation_ = operation;
    pending_panel_ = side;
    pending_path_ = std::move(path);
    pending_connection_id_ = ConnectionId();
    layer_index_ = 1;
}

bool RemoteFilesModalContent::PendingNeedsInput() const {
    return pending_operation_ != PendingOperation::None &&
        pending_operation_ != PendingOperation::ClearCache &&
        pending_operation_ != PendingOperation::ErrorDetails;
}

void RemoteFilesModalContent::ConfirmPendingOperation() {
    if (pending_operation_ == PendingOperation::None ||
        pending_operation_ == PendingOperation::ErrorDetails) {
        return;
    }
    if (pending_operation_ == PendingOperation::ClearCache) {
        CancelPendingOperation();
        ClearCachedRemoteFiles();
        return;
    }

    IRemoteProvider* provider = Provider(pending_panel_);
    const bool uses_remote = pending_panel_ == PanelSide::Remote ||
        pending_operation_ == PendingOperation::CopyToLocalOverwrite;
    if (!provider || (uses_remote && (!remote_provider_ ||
        ConnectionId() != pending_connection_id_))) {
        pending_error_ = "The connection changed. Cancel and try again.";
        return;
    }

    const auto matches_confirmation = [this](const char* word) {
        std::string confirmation = pending_input_value_;
        std::transform(confirmation.begin(), confirmation.end(), confirmation.begin(),
            [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        return confirmation == word;
    };

    if (pending_operation_ == PendingOperation::CopyToRemoteOverwrite ||
        pending_operation_ == PendingOperation::CopyToLocalOverwrite) {
        if (!matches_confirmation("OVERWRITE")) {
            pending_error_ = "Type OVERWRITE to replace the existing target.";
            return;
        }

        const PendingOperation operation = pending_operation_;
        const RemoteEntry entry = pending_copy_entry_;
        const std::string target_path = pending_path_;
        CancelPendingOperation();

        if (operation == PendingOperation::CopyToRemoteOverwrite) {
            CopyToRemoteConfirmed(entry, target_path);
            return;
        }
        CopyToLocalConfirmed(entry, target_path);
        return;
    }

    std::string error;
    if (pending_operation_ == PendingOperation::MakeDirectory) {
        if (!IsPlainRemoteName(pending_input_value_)) {
            pending_error_ = "Enter a folder name, not a path.";
            return;
        }
        const std::string target = pending_panel_ == PanelSide::Local
            ? FileManager::PathToUtf8(
                FileManager::PathFromUtf8(pending_path_) /
                FileManager::PathFromUtf8(pending_input_value_))
            : JoinRemotePath(pending_path_, pending_input_value_);
        if (!provider->MakeDirectory(target, error)) {
            SetStatus("Could not create folder.", true, std::move(error));
            return;
        }
        CancelPendingOperation();
        LoadPanel(pending_panel_, Panel(pending_panel_).path);
        SetStatus("Created directory.");
        return;
    }

    if (pending_operation_ == PendingOperation::Rename) {
        if (!IsPlainRemoteName(pending_input_value_)) {
            pending_error_ = "Enter a name, not a path.";
            return;
        }
        const std::string target = pending_panel_ == PanelSide::Local
            ? FileManager::PathToUtf8(
                FileManager::PathFromUtf8(pending_path_).parent_path() /
                FileManager::PathFromUtf8(pending_input_value_))
            : JoinRemotePath(RemoteParentPath(pending_path_), pending_input_value_);
        if (!provider->Rename(pending_path_, target, error)) {
            SetStatus("Could not rename item.", true, std::move(error));
            return;
        }
        CancelPendingOperation();
        LoadPanel(pending_panel_, Panel(pending_panel_).path);
        SetStatus("Renamed item.");
        return;
    }

    if (pending_operation_ == PendingOperation::Delete) {
        if (!matches_confirmation("DELETE")) {
            pending_error_ = "Type DELETE to confirm deletion.";
            return;
        }
        const bool success = pending_copy_entry_.type == RemoteEntryType::Directory
            ? provider->RemoveDirectory(pending_path_, error)
            : provider->RemoveFile(pending_path_, error);
        if (!success) {
            SetStatus("Could not delete item.", true, std::move(error));
            return;
        }
        CancelPendingOperation();
        LoadPanel(pending_panel_, Panel(pending_panel_).path);
        SetStatus("Deleted item.");
    }
}

void RemoteFilesModalContent::CancelPendingOperation() {
    const auto previous = pending_operation_;
    pending_operation_ = PendingOperation::None;
    layer_index_ = 0;
    pending_path_.clear();
    pending_connection_id_.clear();
    pending_error_.clear();
    pending_input_label_.clear();
    pending_input_value_.clear();
    pending_input_cursor_ = 0;
    pending_copy_entry_ = RemoteEntry{};
    pending_source_details_.clear();
    pending_target_details_.clear();
    if (previous == PendingOperation::ErrorDetails || previous == PendingOperation::ClearCache) {
        more_button_->TakeFocus();
    } else if (previous != PendingOperation::None) {
        SelectPanel(active_panel_);
    }
}
