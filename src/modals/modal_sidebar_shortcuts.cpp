#include "modal_sidebar_shortcuts.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

#include "ftxui/component/component_options.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/dom/elements.hpp"

#include "keyboard_shortcuts.hpp"

namespace textlt {

namespace {

std::string EntryLabel(char key, const std::string& label) {
    return std::string(1, key) + "  " + label;
}

} // namespace

SidebarShortcutModalContent::SidebarShortcutModalContent(
    const Theme* theme,
    RunCallback run_callback,
    CloseCallback close_callback)
    : theme_(theme),
      run_callback_(std::move(run_callback)),
      close_callback_(std::move(close_callback)) {
    ftxui::MenuOption option = ftxui::MenuOption::Vertical();
    option.on_enter = [this] { TriggerEntry(static_cast<size_t>(selected_entry_)); };
    option.entries_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        ftxui::Element item = ftxui::text(state.label) | ftxui::xflex |
            ftxui::reflect(entry_boxes_[static_cast<size_t>(state.index)]);
        if (state.focused || state.active) {
            return item |
                ftxui::bgcolor(theme.modal_selected_item_bg) |
                ftxui::color(theme.modal_selected_item_fg);
        }
        return item | ftxui::color(theme.modal_text_color);
    };

    menu_ = ftxui::Menu(&entry_labels_, &selected_entry_, option);
    container_ = ftxui::CatchEvent(menu_, [this](ftxui::Event event) {
        return HandleEvent(std::move(event));
    });
}

void SidebarShortcutModalContent::Open(bool text_view) {
    entries_ = {
        {'B', "Toggle sidebar", "sidebar.toggle_file_explorer"},
        {'O', "Opened files (Text)", "sidebar.show_opened_files", true},
        {'F', "Favorites (Text)", "sidebar.show_favorites", true},
        {'D', "Folder (Text)", "sidebar.show_project", true},
        {'P', "Project Management", "sidebar.show_projects", true},
        {'N', "Notes view", "notes.toggle", true},
        {'A', "Actions view", "actions.open", true},
        {'C', "Connect", "connect.open", true},
        {'M', "File manager", "file.open"},
        {'R', "Recent files", "file.recent"},
        {'S', "Search in files", "search.files"},
        {'T', "Text processors", "text_processors.open"},
        {'G', "Git", "git.open"},
    };
    if (text_view) {
        entries_.push_back({'W', "Text statistics", "edit.statistics"});
    }
    entry_labels_.clear();
    for (const Entry& entry : entries_) {
        entry_labels_.push_back(EntryLabel(entry.key, entry.label));
    }
    entry_boxes_.assign(entries_.size(), ftxui::Box{1, 0, 1, 0});
    selected_entry_ = 0;
    last_clicked_entry_ = -1;
    if (container_) {
        container_->TakeFocus();
    }
}

void SidebarShortcutModalContent::Close() {}

bool SidebarShortcutModalContent::IsEntryKey(ftxui::Event event, char key) const {
    const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(key)));
    const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(key)));

    return MatchesPlainShortcutKey(event, lower) ||
        MatchesShortcut(event, ShortcutModifier::Ctrl, lower) ||
        event.input() == "Ctrl+" + std::string(1, upper) ||
        event == ftxui::Event::Special("Ctrl+" + std::string(1, upper));
}

void SidebarShortcutModalContent::TriggerEntry(size_t index) {
    if (index >= entries_.size()) {
        return;
    }

    if (close_callback_) {
        close_callback_();
    }
    if (run_callback_) {
        run_callback_(entries_[index].command_id);
    }
}

bool SidebarShortcutModalContent::HandleEvent(ftxui::Event event) {
    if (event.is_mouse()) {
        return HandleMouseEvent(std::move(event));
    }
    if (event == ftxui::Event::Escape) {
        if (close_callback_) {
            close_callback_();
        }
        return true;
    }

    for (size_t index = 0; index < entries_.size(); ++index) {
        if (IsEntryKey(event, entries_[index].key)) {
            TriggerEntry(index);
            return true;
        }
    }

    return false;
}

bool SidebarShortcutModalContent::HandleMouseEvent(ftxui::Event event) {
    const auto& mouse = event.mouse();
    if (mouse.button != ftxui::Mouse::Left || mouse.motion != ftxui::Mouse::Pressed) {
        return false;
    }

    const auto row = std::find_if(entry_boxes_.begin(), entry_boxes_.end(),
        [&mouse](const auto& box) { return box.Contain(mouse.x, mouse.y); });
    if (row == entry_boxes_.end()) {
        last_clicked_entry_ = -1;
        return false;
    }

    const int index = static_cast<int>(row - entry_boxes_.begin());
    if (entries_[index].switches_workspace) {
        TriggerEntry(static_cast<size_t>(index));
        return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (index == last_clicked_entry_ && now - last_click_time_ <= std::chrono::milliseconds(500)) {
        TriggerEntry(static_cast<size_t>(index));
        return true;
    }

    last_clicked_entry_ = index;
    last_click_time_ = now;
    return false;
}

ftxui::Element SidebarShortcutModalContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    return hbox({
        text(" "),
        menu_ ? menu_->Render() | flex : emptyElement(),
    }) |
        color(theme.modal_text_color);
}

SidebarShortcutModal::SidebarShortcutModal(
    const Theme* theme,
    SidebarShortcutModalContent::RunCallback run_callback,
    SidebarShortcutModalContent::CloseCallback close_callback)
    : theme_(theme),
      run_callback_(std::move(run_callback)),
      request_close_callback_(std::move(close_callback)) {
    content_ = std::make_shared<SidebarShortcutModalContent>(
        theme_,
        run_callback_,
        request_close_callback_);
    modal_ = std::make_shared<ModalWindow>(content_, theme_, request_close_callback_);
}

ftxui::Component SidebarShortcutModal::View() const {
    return modal_;
}

void SidebarShortcutModal::Open(bool text_view) {
    open_ = true;
    if (content_) {
        content_->SetTheme(theme_);
        content_->Open(text_view);
    }
    if (modal_) {
        modal_->SetTheme(theme_);
        modal_->SetFooterVisible(false);
    }
}

void SidebarShortcutModal::Close() {
    open_ = false;
    if (content_) {
        content_->Close();
    }
}

bool SidebarShortcutModal::IsOpen() const {
    return open_;
}

bool SidebarShortcutModal::OnEvent(ftxui::Event event) {
    if (!open_ || !modal_) {
        return false;
    }
    return modal_->OnEvent(std::move(event));
}

} // namespace textlt
