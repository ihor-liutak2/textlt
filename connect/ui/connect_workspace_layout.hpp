#pragma once

#include <algorithm>

namespace textlt::connect_ui {

inline constexpr int kConnectSplitMinWidth = 76;

enum class ConnectColumn {
    LocalConnections,
    Messengers,
    Conversation,
};

struct ConnectWorkspaceLayout {
    int inbox_width = 0;
    int conversation_width = 1;
    int split_width = 0;
};

inline ConnectWorkspaceLayout ComputeConnectWorkspaceLayout(int columns, bool split_requested) {
    const int width = std::max(1, columns - 2);
    ConnectWorkspaceLayout layout;
    const bool split = split_requested && columns >= kConnectSplitMinWidth;
    if (columns >= (split ? 108 : 82)) {
        layout.inbox_width = 30;
    }
    layout.conversation_width = width - (layout.inbox_width ? layout.inbox_width + 2 : 0);
    if (split) {
        layout.split_width = (layout.conversation_width - 2) / 2;
        layout.conversation_width -= layout.split_width + 2;
    }
    return layout;
}

class ConnectNavigationState {
public:
    void Focus(ConnectColumn column) { focused_column_ = column; }
    ConnectColumn FocusedColumn() const { return focused_column_; }

    int ScrollOffset(ConnectColumn column) const {
        if (column == ConnectColumn::LocalConnections) return local_scroll_;
        if (column == ConnectColumn::Messengers) return messenger_scroll_;
        return 0;
    }

    void Scroll(ConnectColumn column, int delta, int maximum) {
        int* offset = nullptr;
        if (column == ConnectColumn::LocalConnections) offset = &local_scroll_;
        if (column == ConnectColumn::Messengers) offset = &messenger_scroll_;
        if (offset) *offset = std::clamp(*offset + delta, 0, std::max(0, maximum));
    }

private:
    ConnectColumn focused_column_ = ConnectColumn::Conversation;
    int local_scroll_ = 0;
    int messenger_scroll_ = 0;
};

} // namespace textlt::connect_ui
