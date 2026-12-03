#include "modal_recent_files.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

#include "file_manager.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/terminal.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {

RecentFilesModalContent::RecentFilesModalContent(
    const Theme* theme,
    DocumentFileController* document_file_controller,
    OpenFileCallback on_open,
    CloseCallback on_close)
    : theme_(theme),
      document_file_controller_(document_file_controller),
      on_open_(std::move(on_open)),
      on_close_(std::move(on_close)) {
    renderer_ = ftxui::CatchEvent(
        ftxui::Renderer([this] { return Render(); }),
        [this](ftxui::Event event) { return OnEvent(std::move(event)); });
    Refresh();
}

void RecentFilesModalContent::Refresh() {
    entries_.clear();
    groups_.clear();
    entry_boxes_.clear();
    selected_entry_ = 0;
    status_.clear();
    last_clicked_entry_ = -1;
    last_click_time_ = {};

    if (document_file_controller_) {
        document_file_controller_->RefreshRecentFiles();
        std::vector<std::vector<DocumentFileController::RecentFileEntry>> grouped_entries;
        for (const DocumentFileController::RecentFileEntry& entry : document_file_controller_->RecentFiles()) {
            auto group = std::find_if(
                groups_.begin(),
                groups_.end(),
                [&entry](const FolderGroup& existing) {
                    return existing.folder_path == entry.folder_path;
                });
            if (group == groups_.end()) {
                groups_.push_back({entry.folder_path, 0, 0});
                grouped_entries.emplace_back();
                group = std::prev(groups_.end());
            }
            grouped_entries[static_cast<size_t>(group - groups_.begin())].push_back(entry);
        }

        for (size_t index = 0; index < groups_.size(); ++index) {
            groups_[index].first_entry = entries_.size();
            groups_[index].entry_count = grouped_entries[index].size();
            entries_.insert(
                entries_.end(),
                grouped_entries[index].begin(),
                grouped_entries[index].end());
        }
    }

    entry_boxes_.resize(entries_.size());
}

void RecentFilesModalContent::OpenSelected() {
    if (selected_entry_ < 0 || selected_entry_ >= static_cast<int>(entries_.size())) {
        return;
    }

    const std::filesystem::path path = entries_[selected_entry_].full_path;
    std::error_code error_code;
    if (!std::filesystem::is_regular_file(path, error_code)) {
        if (document_file_controller_) {
            document_file_controller_->RemoveRecentFile(path);
        }
        Refresh();
        status_ = "Removed missing file";
        return;
    }

    std::string error;
    if (on_open_ && on_open_(path, error)) {
        if (on_close_) {
            on_close_();
        }
        return;
    }

    if (!std::filesystem::is_regular_file(path, error_code)) {
        if (document_file_controller_) {
            document_file_controller_->RemoveRecentFile(path);
        }
        Refresh();
        status_ = "Removed missing file";
        return;
    }
    status_ = error.empty() ? "Unable to open file" : error;
}

ftxui::Element RecentFilesModalContent::RenderTitle() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return text(" " + GetTitle() + " ") | bold | color(theme.modal_accent);
}

ModalSizePreference RecentFilesModalContent::GetModalSizePreference() const {
    const auto terminal = ftxui::Terminal::Size();
    return {std::min(terminal.dimx, 72), std::min(terminal.dimy, 18)};
}

std::string RecentFilesModalContent::GetFooterText() const {
    if (!status_.empty()) {
        return status_;
    }
    if (!HasFiles()) {
        return "Esc closes";
    }
    if (GetModalSizePreference().width < 62) {
        return "Enter opens · Esc closes";
    }
    return "Enter or double-click opens selected file · Esc closes";
}

ftxui::Element RecentFilesModalContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const Color file_color = FileListTextColor(theme);

    if (entries_.empty()) {
        return vbox({
            filler(),
            text("No recent files") | bold | center,
            text("Files you open will appear here.") | dim | center,
            filler(),
        }) | bgcolor(theme.background) | color(file_color);
    }

    Elements rows;
    rows.reserve(entries_.size() + groups_.size());
    const int folder_width = std::max(1, GetModalSizePreference().width - 4);
    for (const FolderGroup& group : groups_) {
        std::string folder = FileManager::PathToUtf8(group.folder_path);
        const int path_width = string_width(folder);
        if (path_width > folder_width) {
            folder = "…" + VisibleLabel(folder, path_width - folder_width + 1, folder_width - 1);
        }
        rows.push_back(text(" " + folder) | size(HEIGHT, EQUAL, 1) | dim);
        for (size_t offset = 0; offset < group.entry_count; ++offset) {
            const size_t index = group.first_entry + offset;
            const DocumentFileController::RecentFileEntry& entry = entries_[index];
            const bool selected = static_cast<int>(index) == selected_entry_;
            Element row = hbox({
                text(selected ? " › " : "   "),
                text(entry.file_name) | xflex,
            }) | size(HEIGHT, EQUAL, 1) | reflect(entry_boxes_[index]);
            if (selected) {
                row = row | focus |
                    bgcolor(theme.modal_selected_item_bg) |
                    color(theme.modal_selected_item_fg);
            }
            rows.push_back(row);
        }
    }

    return vbox(std::move(rows)) |
        vscroll_indicator |
        yframe |
        reflect(list_box_) |
        bgcolor(theme.background) |
        color(file_color);
}

void RecentFilesModalContent::MoveSelection(int delta) {
    if (HasFiles()) {
        selected_entry_ = std::clamp(
            selected_entry_ + delta, 0, static_cast<int>(entries_.size()) - 1);
        last_clicked_entry_ = -1;
    }
}

bool RecentFilesModalContent::OnEvent(ftxui::Event event) {
    if (event == ftxui::Event::ArrowDown || event == ftxui::Event::ArrowUp) {
        MoveSelection(event == ftxui::Event::ArrowDown ? 1 : -1);
        return true;
    }

    if (event == ftxui::Event::Return) {
        OpenSelected();
        return true;
    }

    if (!event.is_mouse()) {
        return false;
    }
    const auto& mouse = event.mouse();
    if (!HasFiles() || !list_box_.Contain(mouse.x, mouse.y)) {
        return false;
    }
    if (mouse.button == ftxui::Mouse::WheelDown || mouse.button == ftxui::Mouse::WheelUp) {
        renderer_->TakeFocus();
        MoveSelection(mouse.button == ftxui::Mouse::WheelDown ? 1 : -1);
        return true;
    }
    if (mouse.button == ftxui::Mouse::Left && mouse.motion == ftxui::Mouse::Pressed) {
        const int clicked_entry = EntryIndexAtMouse(mouse);
        if (clicked_entry >= 0) {
            renderer_->TakeFocus();
            const auto now = std::chrono::steady_clock::now();
            const auto duration =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - last_click_time_).count();
            selected_entry_ = clicked_entry;
            if (duration < 300 && clicked_entry == last_clicked_entry_) {
                last_clicked_entry_ = -1;
                last_click_time_ = {};
                OpenSelected();
                return true;
            }
            last_clicked_entry_ = clicked_entry;
            last_click_time_ = now;
            return true;
        }
        last_clicked_entry_ = -1;
    }

    return false;
}

int RecentFilesModalContent::EntryIndexAtMouse(const ftxui::Mouse& mouse) const {
    for (size_t index = 0; index < entry_boxes_.size(); ++index) {
        if (entry_boxes_[index].Contain(mouse.x, mouse.y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

RecentFilesModal::RecentFilesModal(
    const Theme* theme,
    DocumentFileController* document_file_controller,
    OpenFileCallback on_open)
    : theme_(theme) {
    content_ = std::make_shared<RecentFilesModalContent>(
        theme_,
        document_file_controller,
        std::move(on_open),
        [this] { Close(); });
    modal_ = std::make_shared<ModalWindow>(content_, theme_, [this] { Close(); });
    modal_->SetFooterButtons({
        {"Refresh", [this] {
             content_->Refresh();
             content_->GetMainComponent()->TakeFocus();
         }, ButtonRole::Utility, {}},
        {"Open", [this] { content_->OpenSelected(); },
         ButtonRole::Primary, [this] { return content_->HasFiles(); }},
        {"Close", [this] { Close(); }, ButtonRole::Cancel, {}},
    }, 1);
    modal_->SetBodyFrameScrolling(false);
    modal_->SetCycleBodyWithFooter(true);
    modal_->SetWrapFooterButtons(true);
}

ftxui::Component RecentFilesModal::View() const {
    return modal_;
}

void RecentFilesModal::Open() {
    open_ = true;
    content_->SetTheme(theme_);
    content_->Refresh();
    modal_->SetTheme(theme_);
    content_->GetMainComponent()->TakeFocus();
}

void RecentFilesModal::Close() {
    open_ = false;
}

bool RecentFilesModal::IsOpen() const {
    return open_;
}

bool RecentFilesModal::OnEvent(ftxui::Event event) {
    return open_ && modal_ && modal_->OnEvent(std::move(event));
}

} // namespace textlt
