std::vector<std::filesystem::path> FilesModalContent::SelectedOperationPaths(
    std::string& error) const {
    std::vector<std::filesystem::path> paths;
    const std::vector<int> indices = SortedSelectedIndices();
    if (!indices.empty()) {
        for (int index : indices) {
            if (index < 0 || index >= static_cast<int>(entries_.size())) {
                continue;
            }
            const FileEntry& entry = entries_[static_cast<size_t>(index)];
            if (!IsParentEntry(entry)) {
                paths.push_back(entry.path);
            }
        }
        if (!paths.empty()) {
            return paths;
        }
    }

    std::filesystem::path path;
    if (!SelectedPath(path, error)) {
        return {};
    }
    paths.push_back(path);
    error.clear();
    return paths;
}

std::vector<int> FilesModalContent::SortedSelectedIndices() const {
    std::vector<int> indices;
    indices.reserve(selected_indices_.size());
    for (int index : selected_indices_) {
        if (index >= 0 && index < static_cast<int>(entries_.size())) {
            indices.push_back(index);
        }
    }
    return indices;
}

void FilesModalContent::ClearSelectionMarks() {
    selected_indices_.clear();
    selection_anchor_ = -1;
}

void FilesModalContent::ToggleEntrySelection(int index) {
    if (index < 0 || index >= static_cast<int>(entries_.size())) {
        return;
    }
    if (IsParentEntry(entries_[static_cast<size_t>(index)])) {
        return;
    }
    if (selected_indices_.count(index) > 0) {
        selected_indices_.erase(index);
    } else {
        selected_indices_.insert(index);
    }
    selection_anchor_ = index;
    SelectEntry(index);
}

void FilesModalContent::SelectRangeTo(int index) {
    if (entries_.empty()) {
        return;
    }
    index = std::clamp(index, 0, static_cast<int>(entries_.size()) - 1);
    if (selection_anchor_ < 0 || selection_anchor_ >= static_cast<int>(entries_.size())) {
        selection_anchor_ = selected_entry_;
    }
    const int begin = std::min(selection_anchor_, index);
    const int end = std::max(selection_anchor_, index);
    selected_indices_.clear();
    for (int current = begin; current <= end; ++current) {
        if (!IsParentEntry(entries_[static_cast<size_t>(current)])) {
            selected_indices_.insert(current);
        }
    }
    SelectEntry(index);
}

bool FilesModalContent::IsEntryMarkedSelected(int index) const {
    return selected_indices_.count(index) > 0;
}

void FilesModalContent::MoveSelectionWithRange(int delta) {
    if (entries_.empty()) {
        return;
    }
    const int target = std::clamp(
        selected_entry_ + delta,
        0,
        static_cast<int>(entries_.size()) - 1);
    SelectRangeTo(target);
}

void FilesModalContent::ConfirmSelected() {
    ConfirmSelected(mode_);
}

void FilesModalContent::ConfirmSelected(FilesModalMode mode) {
    if (mode == FilesModalMode::None) {
        SetStatus("No file action selected.");
        return;
    }

    std::filesystem::path target;
    std::string error;
    if (!TargetPathForMode(mode, target, error)) {
        SetStatus(error, true);
        return;
    }

    if (mode == FilesModalMode::ExportSheetCsv) {
        std::error_code status_error;
        if (std::filesystem::exists(target, status_error)) {
            StartConfirmOperation(PendingFileOperation::ReplaceCsvExport,
                "Replace " + FileManager::PathToUtf8(target.filename()) + "?");
            pending_operation_paths_ = {std::move(target)};
            return;
        }
        if (status_error) {
            SetStatus(status_error.message(), true);
            return;
        }
    }
    ConfirmPath(mode, target);
}

void FilesModalContent::ConfirmPath(FilesModalMode mode, const std::filesystem::path& target) {
    std::string error;
    if (on_confirm_path_ && !on_confirm_path_(mode, target, error)) {
        SetStatus(error.empty() ? "Operation failed." : error, true);
        return;
    }

    SetStatus(FooterActionLabel(mode) + " complete: " + FileManager::PathToUtf8(target));
    if (on_close_) {
        on_close_();
    }
}

void FilesModalContent::NavigateUp() {
    if (current_directory_.empty()) {
        return;
    }
    const std::filesystem::path parent = current_directory_.parent_path();
    if (parent.empty() || parent == current_directory_) {
        SetStatus("Already at filesystem root.");
        return;
    }
    LoadDirectory(parent);
}

void FilesModalContent::ActivateSelected(bool double_click) {
    if (entries_.empty()) {
        SetStatus("No item selected.", true);
        return;
    }

    ClampSelection();
    const FileEntry& entry = entries_[static_cast<size_t>(selected_entry_)];
    if (entry.type == FileEntryType::Directory) {
        LoadDirectory(entry.path);
        return;
    }

    if (IsSaveLikeMode()) {
        file_name_input_value_ = entry.name;
        file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
        SetStatus("Selected target file name: " + entry.name);
        return;
    }

    if (double_click || mode_ == FilesModalMode::Open ||
        mode_ == FilesModalMode::Import || mode_ == FilesModalMode::ImportCsv ||
        mode_ == FilesModalMode::ImportActions ||
        mode_ == FilesModalMode::ImportNotesMarkdown || mode_ == FilesModalMode::SendConnectFile) {
        ConfirmSelected();
    }
}

void FilesModalContent::SelectEntry(int index) {
    if (entries_.empty()) {
        selected_entry_ = 0;
        scroll_offset_ = 0;
        return;
    }
    selected_entry_ = std::clamp(index, 0, static_cast<int>(entries_.size()) - 1);
    EnsureSelectionVisible();
    if (IsSaveLikeMode()) {
        const FileEntry& entry = entries_[static_cast<size_t>(selected_entry_)];
        if (entry.type != FileEntryType::Directory) {
            file_name_input_value_ = entry.name;
            file_name_input_cursor_ = static_cast<int>(file_name_input_value_.size());
        }
    }
}

void FilesModalContent::MoveSelection(int delta) {
    if (entries_.empty()) {
        selected_entry_ = 0;
        scroll_offset_ = 0;
        return;
    }
    SelectEntry(selected_entry_ + delta);
}

void FilesModalContent::ClampSelection() {
    if (entries_.empty()) {
        selected_entry_ = 0;
        return;
    }
    selected_entry_ = std::clamp(selected_entry_, 0, static_cast<int>(entries_.size()) - 1);
}

void FilesModalContent::EnsureSelectionVisible() {
    if (entries_.empty()) {
        scroll_offset_ = 0;
        return;
    }
    ClampSelection();
    if (selected_entry_ < scroll_offset_) {
        scroll_offset_ = selected_entry_;
    }
    if (selected_entry_ >= scroll_offset_ + visible_entry_rows_) {
        scroll_offset_ = selected_entry_ - visible_entry_rows_ + 1;
    }
    const int max_offset = std::max(0, static_cast<int>(entries_.size()) - visible_entry_rows_);
    scroll_offset_ = std::clamp(scroll_offset_, 0, max_offset);
}

void FilesModalContent::SortEntries() {
    if (entries_.size() < 2) {
        return;
    }
    const size_t first_sortable = IsParentEntry(entries_.front()) ? 1 : 0;
    std::stable_sort(
        entries_.begin() + static_cast<std::ptrdiff_t>(first_sortable),
        entries_.end(),
        [this](const FileEntry& left, const FileEntry& right) {
            const bool left_directory = left.type == FileEntryType::Directory;
            const bool right_directory = right.type == FileEntryType::Directory;
            if (left_directory != right_directory) {
                return left_directory;
            }

            int comparison = 0;
            switch (sort_column_) {
                case FileSortColumn::Name: {
                    std::string left_name = left.name;
                    std::string right_name = right.name;
                    std::transform(left_name.begin(), left_name.end(), left_name.begin(),
                        [](unsigned char character) {
                            return static_cast<char>(std::tolower(character));
                        });
                    std::transform(right_name.begin(), right_name.end(), right_name.begin(),
                        [](unsigned char character) {
                            return static_cast<char>(std::tolower(character));
                        });
                    comparison = left_name < right_name ? -1 : left_name > right_name ? 1 : 0;
                    break;
                }
                case FileSortColumn::Size:
                    comparison = left.size < right.size ? -1 : left.size > right.size ? 1 : 0;
                    break;
                case FileSortColumn::Modified:
                    if (left.has_modified_time != right.has_modified_time) {
                        return left.has_modified_time;
                    } else if (left.has_modified_time) {
                        comparison = left.modified < right.modified
                            ? -1
                            : left.modified > right.modified ? 1 : 0;
                    }
                    break;
            }
            if (comparison != 0) {
                return sort_ascending_ ? comparison < 0 : comparison > 0;
            }

            std::string left_name = left.name;
            std::string right_name = right.name;
            std::transform(left_name.begin(), left_name.end(), left_name.begin(),
                [](unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            std::transform(right_name.begin(), right_name.end(), right_name.begin(),
                [](unsigned char character) {
                    return static_cast<char>(std::tolower(character));
                });
            return left_name < right_name;
        });
}

void FilesModalContent::SetSortColumn(FileSortColumn column) {
    if (sort_column_ == column) {
        sort_ascending_ = !sort_ascending_;
    } else {
        sort_column_ = column;
        sort_ascending_ = true;
    }

    const std::filesystem::path selected_path =
        selected_entry_ >= 0 && selected_entry_ < static_cast<int>(entries_.size())
            ? entries_[static_cast<size_t>(selected_entry_)].path
            : std::filesystem::path();
    std::vector<std::filesystem::path> marked_paths;
    for (int index : selected_indices_) {
        if (index >= 0 && index < static_cast<int>(entries_.size())) {
            marked_paths.push_back(entries_[static_cast<size_t>(index)].path);
        }
    }

    SortEntries();
    selected_indices_.clear();
    selected_entry_ = 0;
    for (size_t index = 0; index < entries_.size(); ++index) {
        if (entries_[index].path == selected_path) {
            selected_entry_ = static_cast<int>(index);
        }
        if (std::find(marked_paths.begin(), marked_paths.end(), entries_[index].path) !=
            marked_paths.end()) {
            selected_indices_.insert(static_cast<int>(index));
        }
    }
    selection_anchor_ = selected_entry_;
    EnsureSelectionVisible();
}

void FilesModalContent::SetStatus(std::string message, bool error) {
    status_ = std::move(message);
    status_is_error_ = error;
}

bool FilesModalContent::SelectedPath(std::filesystem::path& path, std::string& error) const {
    if (entries_.empty()) {
        error = "No file selected.";
        return false;
    }
    const int safe_index = std::clamp(
        selected_entry_,
        0,
        static_cast<int>(entries_.size()) - 1);
    const FileEntry& entry = entries_[static_cast<size_t>(safe_index)];
    if (IsParentEntry(entry)) {
        error = "Selected item is parent directory.";
        return false;
    }
    path = entry.path;
    return true;
}

bool FilesModalContent::TargetPathForMode(
    FilesModalMode mode, std::filesystem::path& path, std::string& error) const {
    if (mode == FilesModalMode::SaveAs || mode == FilesModalMode::ExportSheetCsv) {
        if (file_name_input_value_.empty()) {
            error = "Enter a file name.";
            return false;
        }
        if (!FileManager::IsPlainName(file_name_input_value_)) {
            error = "Enter only a file name.";
            return false;
        }
        path = current_directory_ / FileManager::PathFromUtf8(file_name_input_value_);
        if (mode == FilesModalMode::ExportSheetCsv) {
            if (!path.has_extension()) path += ".csv";
            if (!FileManager::IsCsvPath(path)) {
                error = "Choose a .csv filename.";
                return false;
            }
        }
        return true;
    }

    const bool directory_mode =
        mode == FilesModalMode::OpenFolder || mode == FilesModalMode::SelectDirectory;
    if (directory_mode && !current_directory_.empty()) {
        path = current_directory_;
        error.clear();
        return true;
    }

    if (!SelectedPath(path, error)) {
        return false;
    }

    std::error_code status_error;
    if (directory_mode) {
        if (std::filesystem::is_directory(path, status_error)) {
            return true;
        }
        error = "Select a project directory.";
        return false;
    }
    if (std::filesystem::is_directory(path, status_error)) {
        error = "Selected item is a directory.";
        return false;
    }
    return true;
}

FileFilter FilesModalContent::FilterForMode() const {
    FileFilter filter;
    filter.show_directories = true;
    filter.show_files = true;
    filter.show_hidden = true;
    switch (mode_) {
        case FilesModalMode::Import:
            filter.extensions = {".docx", ".fb2", ".fb2.zip", ".rtf", ".odt", ".ott", ".gdoc", ".csv", ".xlsx"};
            break;
        case FilesModalMode::ImportCsv:
        case FilesModalMode::ExportSheetCsv:
            filter.extensions = {".csv"};
            break;
        case FilesModalMode::ImportActions:
            filter.extensions = {".env", ".env.*", ".properties", ".yaml", ".yml"};
            break;
        case FilesModalMode::ImportNotesMarkdown:
            filter.extensions = {".md", ".markdown", ".mdown", ".mkd", ".txt"};
            break;
        case FilesModalMode::SelectDirectory:
        case FilesModalMode::OpenFolder:
        case FilesModalMode::None:
        case FilesModalMode::Open:
        case FilesModalMode::SendConnectFile:
        case FilesModalMode::SaveAs:
            break;
    }
    return filter;
}

bool FilesModalContent::IsParentEntry(const FileEntry& entry) const {
    return entry.type == FileEntryType::Directory && entry.name == "..";
}

bool FilesModalContent::IsFileActionMode() const {
    return mode_ != FilesModalMode::None;
}

bool FilesModalContent::IsSaveLikeMode() const {
    return mode_ == FilesModalMode::SaveAs || mode_ == FilesModalMode::ExportSheetCsv;
}
