#include "connect_workspace.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/screen/terminal.hpp"
#include "telegram/telegram_provider.hpp"
#include "textlt/connect/irc_provider.hpp"
#include "textlt/connect/textlt_provider.hpp"
#include "theme.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt::connect_ui {
namespace {

using namespace ftxui;
using namespace connect;

bool LeftPress(Event event) {
    return event.is_mouse() && event.mouse().button == Mouse::Left &&
        event.mouse().motion == Mouse::Pressed;
}

std::string ProviderLabel(std::string_view id) {
    if (id == kTextLTProviderId) return "TextLT";
    if (id == kLocalSendProviderId) return "LocalSend";
    if (id == kIrcProviderId) return "IRC";
    return "Telegram";
}

bool IsServer(const std::pair<std::string, std::string>& key) {
    return key.first == kIrcProviderId && !key.second.empty() &&
        key.second.find('/') == key.second.size() - 1;
}

} // namespace

void ConnectWorkspace::OpenConversation(const PeerKey& key, bool take_focus) {
    if (!IsServer(key) && std::find(open_conversations_.begin(), open_conversations_.end(), key) ==
        open_conversations_.end()) {
        open_conversations_.push_back(key);
    }
    Select(key);
    if (!Selected()->scroll) Selected()->unread = false;
    panel_ = Panel::Inbox;
    inbox_open_ = false;
    active_ = IsIrcServerSelected() ? irc_target_input_ : composer_;
    navigation_state_.Focus(ConnectColumn::Conversation);
    if (take_focus) active_->TakeFocus();
}

void ConnectWorkspace::CloseConversation(const PeerKey& key) {
    // Callers may pass an entry from open_conversations_ itself.
    const PeerKey closed = key;
    open_conversations_.erase(std::remove(open_conversations_.begin(), open_conversations_.end(), closed),
                              open_conversations_.end());
    if (split_peer_ == closed) split_peer_.reset();
    if (selected_ != closed) return;
    CloseStructuredPicker();
    if (split_peer_) {
        const auto remaining = *split_peer_;
        split_peer_.reset();
        OpenConversation(remaining);
    } else if (!open_conversations_.empty()) {
        OpenConversation(open_conversations_.back());
    } else {
        auto* chat = Selected();
        chat->draft = std::exchange(draft_, {});
        chat->pin = std::exchange(pin_, {});
        selected_.reset();
        FocusColumn(new_button_, ConnectColumn::Conversation);
    }
}

void ConnectWorkspace::MarkActivity(Conversation& chat) {
    chat.activity = ++activity_;
    const bool reading = Focused() && &chat == Selected() && !chat.scroll &&
        panel_ == Panel::Inbox && !InboxOnly() && !pending_share_ && !preview_;
    if (!reading) chat.unread = true;
}

void ConnectWorkspace::ShowPanel(Panel panel) {
    CloseMessageMenu();
    CloseStructuredPicker();
    panel_ = panel;
    setup_peer_.reset();
    switch (panel) {
    case Panel::New:
    case Panel::Manage:
        FocusColumn(provider_buttons_.front(), ConnectColumn::Conversation);
        break;
    case Panel::TextLT:
        FocusColumn(toggle_native_, ConnectColumn::LocalConnections);
        break;
    case Panel::LocalSend:
        FocusColumn(toggle_localsend_, ConnectColumn::LocalConnections);
        break;
    case Panel::Telegram:
        FocusColumn(toggle_telegram_, ConnectColumn::Messengers);
        break;
    case Panel::Irc:
        FocusColumn(messenger_navigator_, ConnectColumn::Messengers);
        break;
    case Panel::Inbox:
        FocusColumn(inbox_navigator_, ConnectColumn::Conversation);
        break;
    }
}

void ConnectWorkspace::ToggleSplit() {
    if (split_peer_) {
        split_peer_.reset();
        return;
    }
    const auto other = std::find_if(open_conversations_.rbegin(), open_conversations_.rend(),
        [&](const PeerKey& key) { return key != selected_ && !IsServer(key); });
    if (!selected_ || IsIrcServerSelected() || other == open_conversations_.rend()) return;
    split_peer_ = *other;
    active_on_right_ = false;
    inbox_open_ = false;
    FocusColumn(composer_, ConnectColumn::Conversation);
}

void ConnectWorkspace::OpenTabMenu(const PeerKey& key, int x, int y) {
    CloseMessageMenu();
    const bool open = std::find(open_conversations_.begin(), open_conversations_.end(), key) !=
        open_conversations_.end();
    message_menu_.Open(x, y, {
        {"open", "Open conversation"},
        {"split", "Open in Split", selected_ && selected_ != key && !IsServer(key) && !IsIrcServerSelected() &&
            Terminal::Size().dimx >= kConnectSplitMinWidth},
        {"close", "Close tab", open},
        {"clear", "Clear all", !IsServer(key) && !conversations_.at(key).messages.empty()},
    }, [this, key, x, y](const std::string& command) {
        if (command == "close") {
            CloseConversation(key);
        } else if (command == "split" && selected_ && selected_ != key) {
            split_peer_ = selected_;
            active_on_right_ = true;
            OpenConversation(key);
        } else if (command == "open") {
            OpenConversation(key);
        } else if (command == "clear") {
            ConfirmClearHistory(key, x, y);
        }
    });
}

void ConnectWorkspace::ConfirmClearHistory(const PeerKey& key, int x, int y) {
    const auto found = conversations_.find(key);
    if (found == conversations_.end() || found->second.messages.empty() || preview_ || pending_share_) return;
    const auto count = found->second.messages.size();
    message_menu_.Open(x, y, {
        {"title", "Clear local history for " + ConversationLabel(key, 30) + "?", false},
        {"cancel", "Cancel"},
        {"confirm", "Clear all messages"},
    }, [this, key, count](const std::string& command) {
        if (command != "confirm" || preview_ || pending_share_) return;
        const auto current = conversations_.find(key);
        if (current == conversations_.end()) return;
        auto& chat = current->second;
        // Keep messages received while the confirmation was open.
        chat.messages.erase(chat.messages.begin(), chat.messages.begin() + std::min(count, chat.messages.size()));
        chat.scroll = 0;
        if (chat.messages.empty()) chat.unread = false;
        Report(NotificationType::Success, "Local chat history cleared");
    });
}

std::string ConnectWorkspace::ConversationLabel(const PeerKey& key, int width) const {
    const auto& chat = conversations_.at(key);
    auto name = chat.name;
    if (key.first == kIrcProviderId && !IsServer(key)) {
        const auto separator = name.rfind(" / ");
        if (separator != std::string::npos) {
            name = name.substr(separator + 3) + " / " + name.substr(0, separator);
        }
    }
    const auto suffix = " · " + ProviderLabel(key.first);
    const auto label = name + suffix;
    if (string_width(label) > width) {
        const int room = width - string_width(suffix);
        if (room >= 3) return VisibleLabel(name, 0, room - 1) + "…" + suffix;
    }
    return VisibleLabel(label, 0, width);
}

std::string ConnectWorkspace::ConversationAttention(const Conversation& chat) const {
    if (chat.offer || !chat.telegram_offers.empty()) return "Offer";
    if (chat.unread) return "Unread";
    const auto& draft = selected_ && &chat == &conversations_.at(*selected_) ? draft_ : chat.draft;
    if (!draft.empty()) {
        return "Draft";
    }
    if (chat.active_transfer) return "Transfer";
    return {};
}

std::size_t ConnectWorkspace::AttentionCount() const {
    return std::count_if(conversations_.begin(), conversations_.end(), [](const auto& entry) {
        const auto& chat = entry.second;
        return chat.unread || chat.offer || !chat.telegram_offers.empty();
    });
}

bool ConnectWorkspace::InboxOnly() const {
    return inbox_open_ &&
        !ComputeConnectWorkspaceLayout(Terminal::Size().dimx, split_peer_ && !IsIrcServerSelected()).inbox_width;
}

bool ConnectWorkspace::NeedsConnectionAction() {
    if (!selected_ || IsIrcServerSelected() ||
        ComputeConnectWorkspaceLayout(Terminal::Size().dimx, split_peer_.has_value()).conversation_width < 34) {
        return false;
    }
    if (selected_->first == kIrcProviderId) return !CanSendIrcMessage();
    if (selected_->first == kTextLTProviderId) return !native_running_;
    if (selected_->first == kLocalSendProviderId) return !localsend_runtime_.listening;
    return !telegram_provider_->Running();
}

void ConnectWorkspace::OpenSelectedConnectionSetup() {
    if (!selected_) return;
    if (selected_->first == kIrcProviderId) {
        const auto server = SelectedIrcServer();
        const auto profiles = irc_provider_->Profiles();
        const auto profile = std::find_if(profiles.begin(), profiles.end(),
            [&](const auto& entry) { return entry.id == server; });
        if (profile != profiles.end()) {
            const PeerKey key{kIrcProviderId, server + "/"};
            Get({key.first, key.second}).name = profile->name;
            OpenConversation(key);
        } else {
            ShowPanel(Panel::Irc);
        }
    } else if (selected_->first == kTextLTProviderId) {
        ShowPanel(Panel::TextLT);
    } else if (selected_->first == kLocalSendProviderId) {
        ShowPanel(Panel::LocalSend);
    } else {
        ShowPanel(Panel::Telegram);
    }
}

Element ConnectWorkspace::RenderConversationTabs(int width) {
    tab_rows_.clear();
    tab_rows_.reserve(open_conversations_.size());
    Elements tabs;
    for (const auto& key : open_conversations_) {
        const auto& chat = conversations_.at(key);
        const std::string marker = chat.offer || !chat.telegram_offers.empty() ? "! "
            : chat.unread ? "• " : "  ";
        const int label_width = std::max(4, std::min(28, width - 7));
        auto tab = text(marker + ConversationLabel(key, label_width) + " ┊×");
        tab_rows_.push_back({key, {1, 0, 1, 0}, 0});
        if (selected_ == key) {
            tab |= color(theme_.modal_selected_item_fg) | bgcolor(theme_.modal_selected_item_bg) | focus;
            if (tabs_navigator_->Focused()) tab |= underlined;
        } else {
            tab |= color(theme_.foreground);
        }
        tabs.push_back(tab | reflect(tab_rows_.back().box));
        tabs.push_back(text("  "));
    }
    return hbox(std::move(tabs)) | xframe | size(WIDTH, LESS_THAN, width) | reflect(tabs_box_);
}

bool ConnectWorkspace::TabsEvent(Event event) {
    if (event.is_mouse()) {
        if (!LeftPress(event)) return false;
        for (const auto& row : tab_rows_) {
            if (!row.box.Contain(event.mouse().x, event.mouse().y)) continue;
            if (event.mouse().x == row.box.x_max) CloseConversation(row.key);
            else OpenConversation(row.key);
            return true;
        }
        return false;
    }
    if (open_conversations_.empty()) return false;
    const auto current = std::find(open_conversations_.begin(), open_conversations_.end(), selected_);
    if (event == Event::Delete && current != open_conversations_.end()) {
        const auto key = *current;
        CloseConversation(key);
        if (selected_) FocusColumn(tabs_navigator_, ConnectColumn::Conversation);
        return true;
    }
    if (event == Event::Return) {
        OpenConversation(current == open_conversations_.end() ? open_conversations_.front() : *current);
        return true;
    }
    if (event != Event::ArrowLeft && event != Event::ArrowRight) return false;
    const int count = static_cast<int>(open_conversations_.size());
    const int index = current == open_conversations_.end() ? 0
        : (static_cast<int>(current - open_conversations_.begin()) + count +
              (event == Event::ArrowLeft ? -1 : 1)) % count;
    OpenConversation(open_conversations_[index]);
    FocusColumn(tabs_navigator_, ConnectColumn::Conversation);
    return true;
}

Element ConnectWorkspace::RenderInbox(int width) {
    const auto authorized = telegram_provider_->AuthorizedChats();
    for (const auto& entry : authorized) {
        auto& chat = Get({telegram::kTelegramProviderId, entry.id});
        chat.name = entry.title.empty() ? entry.id : entry.title;
    }
    inbox_rows_.clear();
    inbox_rows_.reserve(conversations_.size());
    for (const auto& [key, chat] : conversations_) {
        if (key.first == telegram::kTelegramProviderId && std::none_of(authorized.begin(), authorized.end(),
                [&](const auto& entry) { return entry.id == key.second; })) continue;
        if (IsServer(key)) continue;
        const bool open = std::find(open_conversations_.begin(), open_conversations_.end(), key) !=
            open_conversations_.end();
        if (chat.activity || chat.configured || !chat.messages.empty() || !chat.draft.empty() ||
            open || key.first == telegram::kTelegramProviderId || key.first == kIrcProviderId) {
            inbox_rows_.push_back({key, {1, 0, 1, 0}, 0});
        }
    }
    std::stable_sort(inbox_rows_.begin(), inbox_rows_.end(), [&](const PeerRow& left, const PeerRow& right) {
        const auto order = [&](const PeerKey& key) {
            const auto& chat = conversations_.at(key);
            return std::tuple{chat.offer.has_value(), chat.unread, chat.activity};
        };
        return order(left.key) > order(right.key);
    });
    // Keep the highest-priority conversation's provider first in each remaining group.
    for (auto first = inbox_rows_.begin(); first != inbox_rows_.end();) {
        first = std::stable_partition(first + 1, inbox_rows_.end(), [&](const PeerRow& row) {
            return row.key.first == first->key.first;
        });
    }
    inbox_index_ = std::clamp(inbox_index_, 0, std::max(0, static_cast<int>(inbox_rows_.size()) - 1));
    Elements rows;
    for (std::size_t index = 0; index < inbox_rows_.size(); ++index) {
        auto& row = inbox_rows_[index];
        if (index > 0 && row.key.first != inbox_rows_[index - 1].key.first) {
            rows.push_back(text(""));
        }
        row.content_row = static_cast<int>(rows.size());
        const auto& chat = conversations_.at(row.key);
        auto attention = ConversationAttention(chat);
        const int title_width = std::max(1, width - string_width(attention) - 3);
        auto entry = hbox({text(" " + ConversationLabel(row.key, title_width)), filler(),
            text(attention + " ")});
        if (selected_ == row.key) {
            entry |= color(theme_.modal_selected_item_fg) | bgcolor(theme_.modal_selected_item_bg);
        } else if (!attention.empty()) {
            entry |= color(theme_.header);
        }
        if (inbox_navigator_->Focused() && static_cast<int>(index) == inbox_index_) {
            entry = entry | bold | underlined;
        }
        rows.push_back(entry | reflect(row.box));
    }
    const int focus_row = inbox_rows_.empty() ? 0 : inbox_rows_[inbox_index_].content_row;
    if (rows.empty() && selected_) rows.push_back(text(" No recent conversations") | dim);
    return vbox({
        text(" Conversations") | bold | color(theme_.header),
        text(""),
        vbox(std::move(rows)) | focusPosition(0, focus_row) | yframe | flex,
        manage_button_->Render(),
    }) | size(WIDTH, EQUAL, width) | reflect(inbox_box_);
}

bool ConnectWorkspace::InboxEvent(Event event) {
    if (event.is_mouse()) {
        if (LeftPress(event)) {
            for (const auto& row : inbox_rows_) {
                if (!row.box.Contain(event.mouse().x, event.mouse().y)) continue;
                OpenConversation(row.key);
                return true;
            }
            FocusColumn(inbox_navigator_, ConnectColumn::Conversation);
            return true;
        }
        if (event.mouse().button == Mouse::WheelUp) inbox_index_ -= 3;
        else if (event.mouse().button == Mouse::WheelDown) inbox_index_ += 3;
        else return false;
    } else if (event == Event::ArrowUp) {
        --inbox_index_;
    } else if (event == Event::ArrowDown) {
        ++inbox_index_;
    } else if (event == Event::Return && !inbox_rows_.empty()) {
        OpenConversation(inbox_rows_[inbox_index_].key);
    } else {
        return false;
    }
    return true;
}

Components ConnectWorkspace::WorkspaceControls() const {
    Components controls{panel_ == Panel::Inbox ? inbox_button_ : back_button_, new_button_};
    if (panel_ == Panel::Inbox && selected_ && !IsIrcServerSelected() &&
        Terminal::Size().dimx >= kConnectSplitMinWidth && open_conversations_.size() > 1) {
        controls.push_back(split_peer_ ? close_split_button_ : split_button_);
    }
    return controls;
}

bool ConnectWorkspace::WorkspaceControlsEvent(Event event) {
    const auto mouse = event.mouse();
    const auto in_box = [&](const Box& box) { return box.Contain(mouse.x, mouse.y); };
    if (in_box(toolbar_box_)) {
        for (const auto& control : WorkspaceControls()) {
            if (control->OnEvent(event)) return true;
        }
    }
    if (in_box(setup_box_) && (panel_ == Panel::New || panel_ == Panel::Manage)) {
        for (const auto& button : provider_buttons_) {
            if (button->OnEvent(event)) return true;
        }
        return panel_ == Panel::Manage && diagnostics_button_->OnEvent(event);
    }
    if (in_box(tabs_box_)) return TabsEvent(event);
    if (in_box(inbox_box_)) {
        return manage_button_->OnEvent(event) || InboxEvent(event);
    }
    return false;
}

Element ConnectWorkspace::RenderSetup(int width) {
    if (panel_ == Panel::New || panel_ == Panel::Manage) {
        Elements rows{text(panel_ == Panel::New ? " New connection" : " Manage connections") |
            bold | color(theme_.header), text("")};
        for (const auto& button : provider_buttons_) rows.push_back(hbox({button->Render(), filler()}));
        if (panel_ == Panel::Manage) rows.push_back(hbox({diagnostics_button_->Render(), filler()}));
        return vbox(std::move(rows)) | size(WIDTH, EQUAL, width);
    }
    if (panel_ == Panel::TextLT || panel_ == Panel::LocalSend) return RenderNavigator(width);
    return RenderMessengerNavigator(width);
}

} // namespace textlt::connect_ui
