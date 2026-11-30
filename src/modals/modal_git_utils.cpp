#include "modals/modal_git.hpp"

#include <algorithm>
#include <sstream>

#include "ftxui/dom/elements.hpp"

namespace textlt {

void GitModalContent::RefreshAll() {
    RefreshStatus();
    RefreshBranches();
    if (selected_tab_ == static_cast<int>(Tab::Remote)) {
        RefreshRemoteBranches();
    }
    if (selected_tab_ == static_cast<int>(Tab::Tags)) {
        RefreshTags();
    }
    if (selected_tab_ == static_cast<int>(Tab::Diff)) {
        RefreshDiff();
    }
    if (selected_tab_ == static_cast<int>(Tab::Compare)) {
        RefreshCompareRefs();
        RefreshCompareFiles();
    }
}


void GitModalContent::RunAndRefresh(
    const std::string& action,
    const GitManager::CommandResult& result,
    OperationFeedback feedback) {
    RefreshAll();
    if (result.success()) {
        const auto message = action + " completed.";
        if (feedback == OperationFeedback::ErrorsOnly) status_ = message;
        else ReportOperation(NotificationType::Success, message);
        return;
    }

    const std::string output = TrimForDisplay(result.output, 140);
    const bool conflicts = feedback == OperationFeedback::ConflictAware &&
        std::any_of(status_entries_.begin(), status_entries_.end(), [](const auto& entry) {
            const char x = entry.index_status;
            const char y = entry.worktree_status;
            return x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D');
        });
    if (conflicts) {
        ReportOperation(NotificationType::Warning,
            action + " has conflicts. Resolve them before continuing.", output);
    } else {
        ReportOperation(NotificationType::Error, action + " failed.", output);
    }
}

void GitModalContent::ReportOperation(
    NotificationType type, std::string summary, std::string details) {
    status_ = summary;
    if (!details.empty()) status_ += " " + details;
    if (notify_) notify_(type, "Git: " + summary);
}

bool GitModalContent::HasUncommittedChanges() const {
    return !status_entries_.empty();
}

bool GitModalContent::HasStagedFiles() const {
    for (const GitManager::StatusEntry& entry : status_entries_) {
        if (entry.IsStaged()) {
            return true;
        }
    }
    return false;
}

std::string GitModalContent::SelectedFilePath() const {
    if (selected_status_ < 0 || selected_status_ >= static_cast<int>(status_entries_.size())) {
        return "";
    }
    return status_entries_[static_cast<size_t>(selected_status_)].path;
}

std::string GitModalContent::SelectedBranchName() const {
    if (selected_branch_ < 0 || selected_branch_ >= static_cast<int>(branches_.size())) {
        return "";
    }
    return branches_[static_cast<size_t>(selected_branch_)];
}

std::filesystem::path GitModalContent::RepositoryPath() const {
    if (!repo_root_.empty()) {
        return repo_root_;
    }
    return git_manager_ ? git_manager_->RepositoryRoot() : std::filesystem::current_path();

}

void GitModalContent::SplitOutputLines(
    const std::string& output,
    std::vector<std::string>* lines) const {
    if (!lines) {
        return;
    }
    lines->clear();
    std::istringstream stream(output);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines->push_back(line);
    }
}

std::string GitModalContent::TrimForDisplay(const std::string& text, size_t max_size) const {
    std::string value = text;
    value.erase(std::remove(value.begin(), value.end(), '\r'), value.end());
    std::replace(value.begin(), value.end(), '\n', ' ');
    if (value.size() <= max_size) {
        return value;
    }
    if (max_size <= 3) {
        return value.substr(0, max_size);
    }
    return value.substr(0, max_size - 3) + "...";
}


ftxui::Element GitModalContent::RenderTextLines(
    const std::vector<std::string>& lines,
    const std::string& empty_text,
    int scroll_offset) const {
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (lines.empty()) {
        return ftxui::text(empty_text) | ftxui::color(theme.modal_text_color) | ftxui::frame;
    }

    ftxui::Elements rows;
    const size_t start = static_cast<size_t>(std::max(0, std::min(
        scroll_offset,
        static_cast<int>(lines.size()) - 1)));
    for (size_t index = start; index < lines.size(); ++index) {
        rows.push_back(ftxui::text(lines[index]) | ftxui::color(theme.modal_text_color));
    }
    return ftxui::vbox(std::move(rows)) | ftxui::vscroll_indicator | ftxui::frame;
}


} // namespace textlt
