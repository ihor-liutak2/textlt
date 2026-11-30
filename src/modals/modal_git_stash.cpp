#include "modals/modal_git.hpp"

#include <algorithm>
#include <utility>

#include "ftxui/component/component_options.hpp"

namespace textlt {

void GitModalContent::BuildStashComponents() {
    using namespace ftxui;
    auto menu_option = MenuOption::Vertical();
    menu_option.entries_option.transform = [this](const EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        auto row = text(state.label);
        return state.active || state.focused
            ? row | bold | bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg)
            : row | color(theme.modal_text_color);
    };
    stash_files_menu_ = Menu(&stash_files_, &selected_stash_file_, menu_option);
    menu_option.on_change = [this] { RefreshStashFiles(); };
    menu_option.on_enter = [this] { OpenStashDiff(); };
    stash_menu_ = Menu(&stash_labels_, &selected_stash_, menu_option);

    const auto checkbox = [this](std::string label, bool* value, std::function<void()> on_change = {}) {
        auto option = CheckboxOption::Simple();
        option.transform = [this](const EntryState& state) {
            const Theme& theme = theme_ ? *theme_ : FallbackTheme();
            auto row = text((state.state ? "[x] " : "[ ] ") + state.label);
            return state.focused
                ? row | bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg)
                : row | color(theme.modal_text_color);
        };
        if (on_change) option.on_change = std::move(on_change);
        return Checkbox(std::move(label), value, option);
    };
    stash_restore_index_checkbox_ = checkbox("Restore staged state", &stash_restore_index_);
    stash_footer_buttons_ = {
        MakeTextButton("New", [this] { OpenNewStash(); }),
        MakeTextButton("Apply", [this] { RestoreSelectedStash(false); }),
        MakeTextButton("Pop", [this] { RestoreSelectedStash(true); }),
        MakeTextButton("Drop", [this] { ConfirmDropStash(); }),
        MakeTextButton("Diff", [this] { OpenStashDiff(); }),
        MakeTextButton("Refresh", [this] { RefreshStashes(true); }),
        MakeTextButton("Copy output", [this] {
            if (stash_output_.empty()) {
                status_ = "No stash command output to copy.";
                return;
            }
            status_ = write_clipboard_ && write_clipboard_(stash_output_)
                ? "Stash command output copied." : ClipboardController::kWriteFailed;
        }),
    };
    stash_tab_container_ = Container::Vertical({
        stash_restore_index_checkbox_,
        Maybe(stash_menu_, [this] { return !stashes_.empty(); }),
        Maybe(stash_files_menu_, [this] { return !stash_files_.empty(); }),
        Container::Horizontal(stash_footer_buttons_),
    });

    InputOption message_option;
    message_option.multiline = false;
    message_option.transform = [this](InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return theme.InputTransform(std::move(state));
    };
    stash_message_input_ = ClipboardController::MakeInput(&stash_message_, "optional message", message_option);
    stash_untracked_checkbox_ = checkbox("Include untracked files", &stash_options_.include_untracked, [this] {
        if (stash_options_.include_untracked) stash_options_.staged_only = false;
    });
    stash_keep_index_checkbox_ = checkbox("Keep staged changes", &stash_options_.keep_index, [this] {
        if (stash_options_.keep_index) stash_options_.staged_only = false;
    });
    stash_staged_checkbox_ = checkbox("Staged changes only", &stash_options_.staged_only, [this] {
        if (stash_options_.staged_only) {
            stash_options_.include_untracked = false;
            stash_options_.keep_index = false;
        }
    });
    stash_create_button_ = MakeTextButton("Create", [this] { CreateStash(); });
    stash_cancel_button_ = MakeTextButton("Cancel", [this] { CloseNewStash(); });
    new_stash_container_ = CatchEvent(Container::Vertical({
        stash_message_input_, stash_untracked_checkbox_, stash_keep_index_checkbox_,
        Maybe(stash_staged_checkbox_, [this] { return stash_staged_supported_; }),
        Container::Horizontal({stash_create_button_, stash_cancel_button_}),
    }), [this](Event event) {
        if (event == Event::Escape) {
            CloseNewStash();
            return true;
        }
        if (event == Event::Return && stash_message_input_->Focused()) {
            CreateStash();
            return true;
        }
        return false;
    });
}

const GitManager::StashEntry* GitModalContent::SelectedStash() const {
    return selected_stash_ >= 0 && selected_stash_ < static_cast<int>(stashes_.size())
        ? &stashes_[static_cast<size_t>(selected_stash_)] : nullptr;
}

void GitModalContent::RefreshStashes(bool announce) {
    if (!git_manager_) return;
    const auto* selected = SelectedStash();
    const std::string hash = selected && stash_repo_root_ == repo_root_ ? selected->hash : "";
    if (stash_repo_root_ != repo_root_) {
        stash_repo_root_ = repo_root_;
        stash_output_.clear();
        stash_restore_index_ = false;
        selected_stash_ = 0;
    }
    const auto result = git_manager_->ListStashes(stashes_);
    stash_labels_.clear();
    int matching_index = -1;
    for (const auto& stash : stashes_) {
        if (matching_index < 0 && stash.hash == hash) matching_index = static_cast<int>(stash_labels_.size());
        stash_labels_.push_back(stash.ref + "  " + stash.date + "  " +
            (stash.branch.empty() ? "" : "[" + stash.branch + "]  ") + stash.message);
    }
    selected_stash_ = matching_index >= 0 ? matching_index :
        std::clamp(selected_stash_, 0, std::max(0, static_cast<int>(stashes_.size()) - 1));
    const bool files_loaded = RefreshStashFiles();
    if (!result.success()) {
        stash_output_ = result.output;
        ReportStash(NotificationType::Error, "Could not list stashes.");
    } else if (announce && files_loaded) {
        status_ = "Stash list refreshed.";
    }
}

bool GitModalContent::RefreshStashFiles() {
    stash_files_.clear();
    selected_stash_file_ = 0;
    stash_files_empty_ = "Select a stash to view its files.";
    const auto* stash = SelectedStash();
    if (!stash) return true;
    const auto result = git_manager_->StashFiles(*stash);
    if (result.success()) {
        SplitOutputLines(result.output, &stash_files_);
        stash_files_empty_ = "No changed files.";
    } else {
        stash_output_ = result.output;
        stash_files_empty_ = "Unable to load changed files.";
        status_ = stash_files_empty_;
    }
    return result.success();
}

void GitModalContent::OpenNewStash() {
    if (!git_manager_) return;
    if (repo_root_.empty()) {
        ReportStash(NotificationType::Error, "No Git working tree found.");
        return;
    }
    const auto capabilities = git_manager_->GetStashCapabilities();
    if (!capabilities.push) {
        ReportStash(NotificationType::Error, "The installed Git does not support stash push.");
        return;
    }
    stash_staged_supported_ = capabilities.staged_only;
    stash_message_.clear();
    stash_options_ = {};
    new_stash_active_ = true;
    confirm_layer_index_ = 3;
    stash_message_input_->TakeFocus();
}

void GitModalContent::CloseNewStash() {
    new_stash_active_ = false;
    confirm_layer_index_ = 0;
    stash_footer_buttons_.front()->TakeFocus();
}

std::filesystem::path GitModalContent::CheckStashWorktree() {
    git_manager_->RefreshNow();
    const auto root = git_manager_->RepositoryRoot();
    if (root.empty()) {
        ReportStash(NotificationType::Error, "No Git working tree found.");
        return {};
    }
    if (stash_workspace_.unsaved_document) {
        const auto title = stash_workspace_.unsaved_document(root);
        if (!title.empty()) {
            ReportStash(NotificationType::Warning, "Save unsaved changes before using stash: " + title);
            return {};
        }
    }
    return root;
}

void GitModalContent::CreateStash() {
    const auto root = CheckStashWorktree();
    if (root.empty()) return;
    CloseNewStash();
    FinishStashWrite(root, git_manager_->CreateStash(stash_message_, stash_options_),
                     "Stash created.", "Could not create stash.");
}

void GitModalContent::RestoreSelectedStash(bool pop) {
    const auto* stash = SelectedStash();
    if (!stash) {
        status_ = "No stash selected.";
        return;
    }
    const auto root = CheckStashWorktree();
    if (root.empty()) return;
    if (root != stash_repo_root_) {
        RefreshStatus();
        RefreshStashes();
        ReportStash(NotificationType::Warning, "The Git working tree changed. Select a stash and try again.");
        return;
    }
    FinishStashWrite(root, git_manager_->RestoreStash(*stash, pop, stash_restore_index_),
                     pop ? "Stash restored and removed." : "Stash applied.",
                     pop ? "Could not pop stash." : "Could not apply stash.");
}

void GitModalContent::ConfirmDropStash() {
    const auto* stash = SelectedStash();
    if (!stash) {
        status_ = "No stash selected.";
        return;
    }
    RequestConfirm("Drop stash", "Permanently remove " + stash->ref +
        " (" + stash->hash.substr(0, 7) + ")?",
        "git stash drop " + stash->ref, [this, stash = *stash, root = stash_repo_root_] {
            RefreshStatus();
            if (repo_root_ != root) {
                RefreshStashes();
                ReportStash(NotificationType::Warning, "The Git working tree changed. Select a stash and try again.");
                return;
            }
            const auto result = git_manager_->DropStash(stash);
            RefreshStashes();
            stash_output_ = result.output;
            ReportStash(result.success() ? NotificationType::Success : NotificationType::Error,
                        result.success() ? "Stash deleted." : "Could not delete stash.");
        }, "drop");
}

void GitModalContent::OpenStashDiff() {
    const auto* stash = SelectedStash();
    if (!stash) {
        status_ = "No stash selected.";
        return;
    }
    const auto result = git_manager_->StashDiff(*stash);
    if (!result.success()) {
        RefreshStashes();
        stash_output_ = result.output;
        ReportStash(NotificationType::Error, "Could not show stash diff.");
        return;
    }
    std::string error;
    if (!on_open_compare_ ||
        !on_open_compare_("diff " + stash->ref + " (" + stash->hash.substr(0, 7) + ")",
                          result.output, "", "", error)) {
        ReportStash(NotificationType::Error, error.empty() ? "Could not open stash diff." : error);
        return;
    }
    if (on_close_) on_close_();
}

void GitModalContent::ReportStash(NotificationType type, std::string message) {
    status_ = message;
    if (stash_workspace_.notify) stash_workspace_.notify(type, std::move(message));
}

void GitModalContent::FinishStashWrite(
    const std::filesystem::path& root, const GitManager::StashResult& result,
    const char* success, const char* failure) {
    // Git can write files even on failure (for example during a conflicted pop).
    RefreshStatus();
    if (stash_workspace_.refresh_workspace) stash_workspace_.refresh_workspace(root);
    RefreshStashes();
    stash_output_ = result.command.output;
    switch (result.outcome) {
        case GitManager::StashOutcome::Success:
            ReportStash(NotificationType::Success, success);
            break;
        case GitManager::StashOutcome::NoChanges:
            ReportStash(NotificationType::Warning, "No changes to stash.");
            break;
        case GitManager::StashOutcome::Conflicts:
            ReportStash(NotificationType::Warning, "Stash conflicts detected.");
            break;
        case GitManager::StashOutcome::Failed:
            ReportStash(NotificationType::Error, failure);
            break;
    }
}

ftxui::Element GitModalContent::RenderStashTab() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return vbox({
        stash_restore_index_checkbox_->Render(),
        separator() | color(theme.modal_border),
        (stash_labels_.empty()
            ? text("No stashes.") | color(theme.modal_text_color)
            : stash_menu_->Render() | vscroll_indicator | yframe) | yflex,
        separator() | color(theme.modal_border),
        text("Changed files") | bold | color(theme.modal_accent),
        (stash_files_.empty()
            ? text(stash_files_empty_) | color(theme.modal_text_color)
            : stash_files_menu_->Render() | vscroll_indicator | yframe) | yflex,
    });
}

ftxui::Element GitModalContent::RenderNewStashOverlay() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return vbox({
        text("New stash") | bold | color(theme.modal_accent),
        separator() | color(theme.modal_border),
        hbox({text("Message: "), stash_message_input_->Render() | xflex}),
        stash_untracked_checkbox_->Render(),
        stash_keep_index_checkbox_->Render(),
        stash_staged_supported_ ? stash_staged_checkbox_->Render() :
            text("Staged changes only (requires newer Git)") | dim | color(theme.modal_text_color),
        hbox({filler(), stash_create_button_->Render(), text(" "), stash_cancel_button_->Render()}),
    }) | size(WIDTH, EQUAL, 58);
}

} // namespace textlt
