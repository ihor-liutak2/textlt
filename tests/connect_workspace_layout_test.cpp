#include <iostream>

#include "connect_workspace_layout.hpp"

using namespace textlt::connect_ui;

bool Check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

int main() {
    const auto wide = ComputeConnectWorkspaceLayout(140, false);
    if (!Check(wide.inbox_width == 30, "wide layout shows the inbox")) return 1;
    if (!Check(wide.conversation_width + wide.inbox_width + 4 == 140,
               "inbox, conversation and gutters fill the terminal")) return 1;

    const auto narrow = ComputeConnectWorkspaceLayout(70, true);
    if (!Check(narrow.inbox_width == 0 && narrow.split_width == 0,
               "narrow layout shows one conversation")) return 1;
    if (!Check(narrow.conversation_width == 68, "narrow conversation fills the usable width")) return 1;

    const auto compact_split = ComputeConnectWorkspaceLayout(kConnectSplitMinWidth, true);
    if (!Check(compact_split.inbox_width == 0, "compact split hides the inbox")) return 1;
    if (!Check(compact_split.conversation_width >= 36 && compact_split.split_width >= 36,
               "compact split leaves room to read and type in both panes")) return 1;

    const auto wide_split = ComputeConnectWorkspaceLayout(128, true);
    if (!Check(wide_split.inbox_width == 30, "wide split keeps the inbox visible")) return 1;
    if (!Check(wide_split.conversation_width + wide_split.split_width + wide_split.inbox_width + 6 == 128,
               "inbox, split conversations and gutters fill the terminal")) return 1;

    ConnectNavigationState state;
    state.Focus(ConnectColumn::LocalConnections);
    state.Scroll(ConnectColumn::LocalConnections, 4, 20);
    state.Focus(ConnectColumn::Messengers);
    state.Scroll(ConnectColumn::Messengers, 2, 10);
    if (!Check(state.FocusedColumn() == ConnectColumn::Messengers, "messenger focus")) return 1;
    if (!Check(state.ScrollOffset(ConnectColumn::LocalConnections) == 4,
               "local scroll remains independent")) return 1;
    if (!Check(state.ScrollOffset(ConnectColumn::Messengers) == 2,
               "messenger scroll remains independent")) return 1;
    state.Scroll(ConnectColumn::LocalConnections, 100, 5);
    if (!Check(state.ScrollOffset(ConnectColumn::LocalConnections) == 5,
               "local scroll is clamped")) return 1;
    state.Focus(ConnectColumn::Conversation);
    if (!Check(state.FocusedColumn() == ConnectColumn::Conversation,
               "conversation focus")) return 1;
    return Check(state.ScrollOffset(ConnectColumn::Conversation) == 0,
                 "conversation does not borrow navigation scroll") ? 0 : 1;
}
