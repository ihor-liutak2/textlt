void RemoteFilesModalContent::CopyToRemote() {
    CancelPendingOperation();
    const RemoteEntry* entry = SelectedEntry(PanelSide::Local);
    if (!entry || IsParentEntry(*entry)) {
        Warn("Select a local file or folder to upload.");
        return;
    }
    if (!EnsureRemoteProvider()) {
        return;
    }

    const std::string remote_target = JoinRemotePath(remote_panel_.path, entry->name);
    const auto target = std::find_if(remote_panel_.entries.begin(), remote_panel_.entries.end(),
        [&](const RemoteEntry& candidate) { return candidate.name == entry->name; });
    if (target != remote_panel_.entries.end()) {
        StartOverwriteConfirmation(PendingOperation::CopyToRemoteOverwrite, *entry, remote_target, *target);
        return;
    }
    CopyToRemoteConfirmed(*entry, remote_target);
}

void RemoteFilesModalContent::CopyToRemoteConfirmed(
    const RemoteEntry& entry,
    const std::string& remote_target) {
    if (!EnsureRemoteProvider()) {
        return;
    }

    std::string error;
    bool success = false;
    if (entry.type == RemoteEntryType::Directory) {
        StartDirectoryTransfer(
            true, entry.path, remote_target, entry.name,
            PanelSide::Remote, remote_panel_.path);
        return;
    } else if (entry.type == RemoteEntryType::File || entry.type == RemoteEntryType::Symlink) {
        success = remote_provider_->Upload(entry.path, remote_target, error);
    } else {
        SetStatus("Only files, symlinks, and directories can be uploaded.", true);
        return;
    }

    if (!success) {
        SetStatus("Upload failed.", true, std::move(error));
        return;
    }
    LoadPanel(PanelSide::Remote, remote_panel_.path);
    SetStatus((entry.type == RemoteEntryType::Directory ? "Uploaded folder: " : "Uploaded: ") + entry.name);
}

void RemoteFilesModalContent::CopyToLocal() {
    CancelPendingOperation();
    const RemoteEntry* entry = SelectedEntry(PanelSide::Remote);
    if (!entry || IsParentEntry(*entry)) {
        Warn("Select a remote file or folder to download.");
        return;
    }
    if (!remote_provider_) {
        SetStatus("Remote provider is not available.", true);
        return;
    }

    const std::string local_target = FileManager::PathToUtf8(
        FileManager::PathFromUtf8(local_panel_.path) / FileManager::PathFromUtf8(entry->name));
    std::error_code exists_error;
    const bool target_exists = std::filesystem::exists(FileManager::PathFromUtf8(local_target), exists_error);
    if (exists_error) {
        SetStatus("Cannot check local target: " + exists_error.message(), true);
        return;
    }
    if (target_exists) {
        StartOverwriteConfirmation(PendingOperation::CopyToLocalOverwrite, *entry, local_target, *entry);
        return;
    }
    CopyToLocalConfirmed(*entry, local_target);
}

void RemoteFilesModalContent::CopyToLocalConfirmed(
    const RemoteEntry& entry,
    const std::string& local_target) {
    if (!remote_provider_) {
        SetStatus("Remote provider is not available.", true);
        return;
    }

    std::string error;
    bool success = false;
    if (entry.type == RemoteEntryType::Directory) {
        StartDirectoryTransfer(
            false, entry.path, local_target, entry.name,
            PanelSide::Local, local_panel_.path);
        return;
    } else if (entry.type == RemoteEntryType::File || entry.type == RemoteEntryType::Symlink) {
        success = remote_provider_->Download(entry.path, local_target, error);
    } else {
        SetStatus("Only files, symlinks, and directories can be downloaded.", true);
        return;
    }

    if (!success) {
        SetStatus("Download failed.", true, std::move(error));
        return;
    }
    LoadPanel(PanelSide::Local, local_panel_.path);
    SetStatus((entry.type == RemoteEntryType::Directory ? "Downloaded folder: " : "Downloaded: ") + entry.name);
}

void RemoteFilesModalContent::StartDirectoryTransfer(
    bool uploading,
    std::string source_path,
    std::string target_path,
    std::string entry_name,
    PanelSide refresh_side,
    std::string refresh_path) {
    if (IsDirectoryTransferRunning()) {
        return;
    }
    if (!remote_provider_) {
        SetStatus("Remote provider is not available.", true);
        return;
    }
    if (directory_transfer_thread_.joinable()) {
        directory_transfer_thread_.join();
    }

    IRemoteProvider* const provider = remote_provider_.get();
    directory_transfer_started_ = std::chrono::steady_clock::now();
    directory_transfer_uploading_ = uploading;
    directory_transfer_running_ = true;
    {
        std::lock_guard<std::mutex> lock(directory_transfer_mutex_);
        directory_transfer_completed_ = false;
        directory_transfer_result_ = {};
    }

    try {
        directory_transfer_thread_ = std::thread(
            [this, provider, uploading, source_path = std::move(source_path),
             target_path = std::move(target_path), entry_name = std::move(entry_name),
             refresh_side, refresh_path = std::move(refresh_path)]() mutable {
                DirectoryTransferResult result;
                result.uploading = uploading;
                result.entry_name = std::move(entry_name);
                result.refresh_side = refresh_side;
                result.refresh_path = std::move(refresh_path);
                try {
                    result.success = uploading
                        ? provider->UploadDirectory(source_path, target_path, result.error)
                        : provider->DownloadDirectory(source_path, target_path, result.error);
                } catch (const std::exception& error) {
                    result.error = error.what();
                } catch (...) {
                    result.error = "Unknown folder transfer error.";
                }

                {
                    std::lock_guard<std::mutex> lock(directory_transfer_mutex_);
                    directory_transfer_result_ = std::move(result);
                    directory_transfer_completed_ = true;
                }
                if (request_redraw_) {
                    try {
                        request_redraw_();
                    } catch (...) {
                        // A redraw request must not terminate the transfer worker.
                    }
                }
            });
    } catch (const std::exception& error) {
        directory_transfer_running_ = false;
        SetStatus("Could not start folder transfer.", true, error.what());
    }
}

void RemoteFilesModalContent::ApplyDirectoryTransferCompletion() {
    DirectoryTransferResult result;
    {
        std::lock_guard<std::mutex> lock(directory_transfer_mutex_);
        if (!directory_transfer_completed_) {
            return;
        }
        result = std::move(directory_transfer_result_);
        directory_transfer_completed_ = false;
    }

    if (directory_transfer_thread_.joinable()) {
        directory_transfer_thread_.join();
    }
    directory_transfer_running_ = false;

    if (!result.success) {
        SetStatus(
            result.uploading ? "Folder upload failed." : "Folder download failed.",
            true,
            std::move(result.error));
        return;
    }
    LoadPanel(result.refresh_side, result.refresh_path);
    SetStatus(
        (result.uploading ? "Uploaded folder: " : "Downloaded folder: ") +
        result.entry_name);
}

void RemoteFilesModalContent::StartOverwriteConfirmation(
    PendingOperation operation,
    const RemoteEntry& entry,
    const std::string& target_path,
    const RemoteEntry& remote_entry) {
    const bool uploading = operation == PendingOperation::CopyToRemoteOverwrite;
    StartOperation(operation, uploading ? PanelSide::Remote : PanelSide::Local, target_path);
    const auto local = LocalOverwriteMetadata(FileManager::PathFromUtf8(uploading ? entry.path : target_path));
    const auto local_details = "Local   " + OverwriteDetails(local);
    const auto remote_details = "Remote  " + OverwriteDetails(remote_entry);
    pending_source_details_ = "Source    " + (uploading ? local_details : remote_details);
    pending_target_details_ = "Existing  " + (uploading ? remote_details : local_details);
    pending_copy_entry_ = entry;
    pending_input_label_.clear();
    pending_input_value_.clear();
    pending_input_cursor_ = 0;
    if (operation_input_) {
        operation_input_->TakeFocus();
    }
}

void RemoteFilesModalContent::CopyActiveToOtherPanel() {
    if (active_panel_ == PanelSide::Local) {
        CopyToRemote();
        return;
    }
    CopyToLocal();
}

void RemoteFilesModalContent::OpenSelectedFile() {
    const RemoteEntry* entry = SelectedEntry(active_panel_);
    if (!entry || IsParentEntry(*entry)) {
        Warn("Select a file to open.");
        return;
    }
    if (entry->type == RemoteEntryType::Directory) {
        OpenSelected(active_panel_);
        return;
    }

    std::filesystem::path local_path;
    std::optional<RemoteEntry> remote_entry_to_cache;
    RemoteConnectionConfig remote_connection_to_cache;

    if (active_panel_ == PanelSide::Local) {
        local_path = FileManager::PathFromUtf8(entry->path);
    } else {
        if (!remote_provider_) {
            SetStatus("Remote provider is not available.", true);
            return;
        }
        if (connections_.empty() || selected_connection_ < 0 ||
            selected_connection_ >= static_cast<int>(connections_.size())) {
            SetStatus("Remote connection is not available.", true);
            return;
        }

        local_path = TempDownloadPath(entry->name);
        std::string error;
        if (!remote_provider_->Download(entry->path, FileManager::PathToUtf8(local_path), error)) {
            SetStatus("Download failed.", true, std::move(error));
            return;
        }
        remote_entry_to_cache = *entry;
        remote_connection_to_cache = connections_[static_cast<size_t>(selected_connection_)];
    }

    std::string error;
    if (!open_local_file_ || !open_local_file_(local_path, error)) {
        SetStatus("Cannot open file.", true, std::move(error));
        return;
    }

    if (remote_entry_to_cache) {
        RememberCachedRemoteFile(local_path, *remote_entry_to_cache, remote_connection_to_cache);
        SetStatus("Opened a local copy. Use Sync Last to upload saved edits.");
        return;
    }
    SetStatus("Opened: " + local_path.filename().string());
}

bool RemoteFilesModalContent::UploadCachedLocalFile(
    const std::filesystem::path& local_path,
    std::string& status,
    std::string& error) {
    status.clear();
    error.clear();

    const std::string key = LocalPathKey(local_path);
    auto iter = std::find_if(
        cached_remote_files_.begin(),
        cached_remote_files_.end(),
        [&key](const CachedRemoteFile& cached) {
            return LocalPathKey(cached.local_path) == key;
        });

    if (iter == cached_remote_files_.end()) {
        return false;
    }

    std::error_code exists_error;
    if (!std::filesystem::is_regular_file(iter->local_path, exists_error)) {
        error = exists_error ? exists_error.message() : "Cached local file does not exist.";
        return false;
    }

    if (!remote_provider_) {
        error = "Remote is disconnected. Press Connect before syncing.";
        return false;
    }
    if (connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size()) ||
        connections_[static_cast<size_t>(selected_connection_)].id != iter->connection.id) {
        error = "Connect the same remote connection that was used to open this cached file.";
        return false;
    }

    if (!remote_provider_->Upload(FileManager::PathToUtf8(iter->local_path), iter->remote_path, error)) {
        return false;
    }

    last_cached_remote_index_ = static_cast<int>(std::distance(cached_remote_files_.begin(), iter));
    status = "Synced: " + iter->remote_name;

    if (remote_provider_ && RemoteParentPath(iter->remote_path) == remote_panel_.path) {
        LoadPanel(PanelSide::Remote, remote_panel_.path);
    }
    return true;
}

void RemoteFilesModalContent::UploadLastOpenedRemoteFile() {
    if (last_cached_remote_index_ < 0 ||
        last_cached_remote_index_ >= static_cast<int>(cached_remote_files_.size())) {
        Warn("Open a remote file before using Sync Last.");
        return;
    }

    const std::filesystem::path local_path =
        cached_remote_files_[static_cast<size_t>(last_cached_remote_index_)].local_path;
    std::string status;
    std::string error;
    if (!UploadCachedLocalFile(local_path, status, error)) {
        SetStatus("Could not sync the saved copy.", true, std::move(error));
        return;
    }
    SetStatus(status);
}


void RemoteFilesModalContent::ClearCachedRemoteFiles() {
    int removed_count = 0;
    int kept_count = 0;
    std::string last_error;

    for (const CachedRemoteFile& cached : cached_remote_files_) {
        std::error_code exists_error;
        if (!std::filesystem::exists(cached.local_path, exists_error)) {
            continue;
        }

        std::error_code remove_error;
        if (std::filesystem::remove(cached.local_path, remove_error)) {
            ++removed_count;
            continue;
        }

        ++kept_count;
        if (last_error.empty()) {
            last_error = remove_error ? remove_error.message() : "file was not removed";
        }
    }

    cached_remote_files_.clear();
    last_cached_remote_index_ = -1;

    if (kept_count > 0) {
        SetStatus(
            "Cleared cache index, but " + std::to_string(kept_count) +
                " cached file(s) were not removed: " + last_error,
            true);
        return;
    }

    SetStatus("Cleared remote cache. Removed files: " + std::to_string(removed_count) + ".");
}

void RemoteFilesModalContent::CopySelectedPath() {
    const RemoteEntry* entry = SelectedEntry(active_panel_);
    const std::string text = entry ? entry->path : Panel(active_panel_).path;
    if (text.empty()) {
        SetStatus("Nothing to copy.", true);
        return;
    }
    const bool written = copy_text_ && copy_text_(text);
    SetStatus(written ? "Copied path." : ClipboardController::kWriteFailed, !written);
}
