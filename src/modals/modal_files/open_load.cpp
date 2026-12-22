void FilesModalContent::Open(
    FilesModalMode mode,
    const std::filesystem::path& start_path,
    std::string suggested_file_name) {
    other_panel_ = {};
    right_active_ = false;
    tabs_.clear();
    active_tab_ = 0;
    first_tab_ = 0;
    mode_ = mode;
    sort_column_ = FileSortColumn::Name;
    sort_ascending_ = true;
    status_is_error_ = false;
    status_ = "Ready.";
    *path_input_selection_ = {};
    *file_name_input_selection_ = {};
    if (context_menu_) {
        context_menu_->Close();
    }
    operation_layer_index_ = 0;
    context_target_path_.clear();
    context_target_is_directory_ = false;
    CancelPendingOperation();
    ClearSelectionMarks();
    file_name_input_value_ = std::move(suggested_file_name);
    file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
    RefreshFavorites();

    std::filesystem::path directory = start_path;
    std::error_code error_code;
    if (directory.empty()) {
        if (start_directory_provider_) {
            directory = start_directory_provider_();
        }
    }
    if (directory.empty()) {
        directory = std::filesystem::current_path(error_code);
    }
    if (!std::filesystem::is_directory(directory, error_code)) {
        const std::string file_name = SuggestedFileNameFromPath(directory);
        if (file_name_input_value_.empty()) {
            file_name_input_value_ = file_name;
            file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
        }
        directory = directory.parent_path();
    }
    if (directory.empty() || !std::filesystem::is_directory(directory, error_code)) {
        directory = std::filesystem::current_path(error_code);
    }

    LoadDirectory(directory);
    if (mode_ == FilesModalMode::ExportSheetCsv && file_name_input_) {
        file_name_input_->TakeFocus();
    } else if (entry_list_component_) {
        entry_list_component_->TakeFocus();
    }
}

void FilesModalContent::Close() {
    scrollbar_grab_row_ = -1;
    mode_ = FilesModalMode::None;
    entries_.clear();
    favorite_boxes_.clear();
    favorite_remove_boxes_.clear();
    entry_boxes_.clear();
    if (context_menu_) {
        context_menu_->Close();
    }
    operation_layer_index_ = 0;
    context_target_path_.clear();
    context_target_is_directory_ = false;
    ClearSelectionMarks();
    CancelPendingOperation();
    last_clicked_entry_ = -1;
}

std::string FilesModalContent::GetTitle() {
    return ModeTitle();
}

ftxui::Element FilesModalContent::RenderTitle() {
    return ftxui::text(GetTitle());
}

void FilesModalContent::Refresh() {
    LoadDirectory(current_directory_);
}

std::array<std::filesystem::path, 4> FilesModalContent::BuiltInDirectories() const {
    return {
        FileManager::UserHomeDirectory(),
        FileManager::UserDocumentsDirectory(),
        FileManager::UserDownloadsDirectory(),
        start_directory_provider_ ? start_directory_provider_() : std::filesystem::path(),
    };
}

void FilesModalContent::RefreshFavorites() {
    favorite_directories_.clear();
    if (!favorite_directories_provider_) {
        return;
    }
    const auto built_in = BuiltInDirectories();
    for (auto& path : favorite_directories_provider_()) {
        if (!path.empty() && !ContainsDirectory(built_in, path) &&
            !ContainsDirectory(favorite_directories_, path)) {
            favorite_directories_.push_back(std::move(path));
        }
    }
}

void FilesModalContent::LoadDirectory(const std::filesystem::path& directory, int tab_index) {
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }

    try {
        std::error_code status_error;
        std::filesystem::path target = directory;
        if (target.empty()) {
            target = std::filesystem::current_path(status_error);
            if (status_error) {
                SetStatus(status_error.message(), true);
                return;
            }
        }
        if (!std::filesystem::is_directory(target, status_error) || status_error) {
            SetStatus("Directory does not exist: " + FileManager::PathToUtf8(target), true);
            return;
        }

        std::vector<FileEntry> listed_entries;
        std::string error;
        if (!file_manager_->ListDirectory(target, FilterForMode(), listed_entries, error)) {
            SetStatus(error.empty() ? "Unable to read directory." : error, true);
            return;
        }

        current_directory_ = target.lexically_normal();
        active_tab_ = tab_index < 0 ? active_tab_ : tab_index;
        if (active_tab_ == static_cast<int>(tabs_.size()))
            tabs_.push_back({current_directory_, {}, {}});
        else
            tabs_[active_tab_].path = current_directory_;
        reveal_tab_ = true;
        last_clicked_entry_ = -1;
        entries_.clear();
        ClearSelectionMarks();

        const std::filesystem::path parent = current_directory_.parent_path();
        if (!parent.empty() && parent != current_directory_) {
            FileEntry parent_entry;
            parent_entry.path = parent;
            parent_entry.name = "..";
            parent_entry.type = FileEntryType::Directory;
            parent_entry.modified = std::filesystem::last_write_time(parent, status_error);
            parent_entry.has_modified_time = !status_error;
            entries_.push_back(std::move(parent_entry));
        }

        for (FileEntry& entry : listed_entries) {
            std::error_code modified_error;
            entry.modified = std::filesystem::last_write_time(entry.path, modified_error);
            entry.has_modified_time = !modified_error;
        }
        entries_.insert(entries_.end(), listed_entries.begin(), listed_entries.end());
        SortEntries();
        selected_entry_ = entries_.empty() ? 0 : std::min(selected_entry_, static_cast<int>(entries_.size()) - 1);
        scroll_offset_ = 0;
        path_input_value_ = FileManager::PathToUtf8(current_directory_);
        path_input_cursor_ = static_cast<int>(path_input_value_.size());
        EnsureSelectionVisible();

        if (entries_.empty()) {
            SetStatus("Directory is empty.");
        } else {
            SetStatus("Enter opens folders or confirms selected file. Double click works too.");
        }
    } catch (const std::exception& e) {
        SetStatus(std::string("Unable to read directory: ") + e.what(), true);
    } catch (...) {
        SetStatus("Unable to read directory.", true);
    }
}

void FilesModalContent::LoadPathFromInput() {
    path_input_selection_->all_selected = false;
    if (!file_manager_) {
        SetStatus("File manager is not available.", true);
        return;
    }

    try {
    std::string error;
    const std::filesystem::path resolved = FileManager::ResolvePath(
        path_input_value_,
        current_directory_,
        error);
    if (!error.empty()) {
        SetStatus(error, true);
        return;
    }

    std::error_code status_error;
    if (std::filesystem::is_directory(resolved, status_error)) {
        LoadDirectory(resolved);
        return;
    }

    if (std::filesystem::is_regular_file(resolved, status_error)) {
        LoadDirectory(resolved.parent_path());
        const std::string name = FileManager::PathToUtf8(resolved.filename());
        for (size_t index = 0; index < entries_.size(); ++index) {
            if (entries_[index].name == name) {
                SelectEntry(static_cast<int>(index));
                break;
            }
        }
        if (IsSaveLikeMode()) {
            file_name_input_value_ = name;
            file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
        }
        return;
    }

    if (IsSaveLikeMode() && !resolved.parent_path().empty() &&
        std::filesystem::is_directory(resolved.parent_path(), status_error)) {
        LoadDirectory(resolved.parent_path());
        file_name_input_value_ = FileManager::PathToUtf8(resolved.filename());
        file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
        SetStatus("Target file name prepared: " + file_name_input_value_);
        return;
    }

    SetStatus("Path is not a directory or file: " + FileManager::PathToUtf8(resolved), true);
    } catch (const std::exception& e) {
        SetStatus(std::string("Unable to load path: ") + e.what(), true);
    } catch (...) {
        SetStatus("Unable to load path.", true);
    }
}

void FilesModalContent::LoadShortcutDirectory(const std::filesystem::path& directory) {
    if (directory.empty()) {
        SetStatus("Directory is not available.", true);
        return;
    }
    last_clicked_entry_ = -1;
    LoadDirectory(directory);
    entry_list_component_->TakeFocus();
}

void FilesModalContent::AddCurrentDirectoryToFavorites() {
    if (current_directory_.empty()) {
        SetStatus("No active directory to add.", true);
        return;
    }
    AddDirectoryToFavorites(current_directory_);
}

void FilesModalContent::AddDirectoryToFavorites(
    const std::filesystem::path& directory) {
    if (directory.empty()) {
        SetStatus("No directory to add.", true);
        return;
    }
    if (ContainsDirectory(BuiltInDirectories(), directory) ||
        ContainsDirectory(favorite_directories_, directory)) {
        SetStatus("Directory already has a shortcut.");
        return;
    }
    std::string error;
    if (on_add_favorite_directory_ &&
        !on_add_favorite_directory_(directory, error)) {
        SetStatus(error.empty() ? "Directory was not added." : error, true);
        return;
    }
    RefreshFavorites();
    SetStatus("Added directory: " + FileManager::PathToUtf8(directory));
}

void FilesModalContent::RemoveCurrentDirectoryFromFavorites() {
    if (current_directory_.empty()) {
        SetStatus("No active directory to remove.", true);
        return;
    }
    if (ContainsDirectory(BuiltInDirectories(), current_directory_)) {
        SetStatus("Built-in directory shortcuts cannot be removed.");
        return;
    }
    RemoveFavoriteDirectory(current_directory_);
}

void FilesModalContent::RemoveFavoriteDirectory(
    const std::filesystem::path& directory) {
    std::string error;
    if (!on_remove_favorite_directory_ ||
        !on_remove_favorite_directory_(directory, error)) {
        SetStatus(error.empty() ? "Directory was not removed." : error, true);
        return;
    }
    RefreshFavorites();
    SetStatus("Removed added directory: " + FileManager::PathToUtf8(directory));
}

void FilesModalContent::CopySelectedPathText() {
    std::string error;
    std::vector<std::filesystem::path> paths = SelectedOperationPaths(error);
    if (!error.empty() && !current_directory_.empty()) {
        paths.clear();
        paths.push_back(current_directory_);
    }

    const std::string text = FileManager::BuildPathText(paths);
    if (text.empty()) {
        SetStatus("Nothing to copy.", true);
        return;
    }
    if (!on_copy_path_ || !on_copy_path_(text)) {
        SetStatus("Could not copy path to the system clipboard.", true);
        if (on_operation_notification_)
            on_operation_notification_(NotificationType::Error, "Could not copy path.");
        return;
    }
    SetStatus("Copied path text.");
    if (on_operation_notification_)
        on_operation_notification_(NotificationType::Success, "Path copied.");
}
