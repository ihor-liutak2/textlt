#pragma once

#include <string>

#include "ui_button.hpp"

namespace textlt {

inline ftxui::Element RenderConfirmationPopup(
    const Theme& theme, const std::string& title, const std::string& message,
    const std::string& confirm_label, ftxui::Box& cancel_box, ftxui::Box& confirm_box,
    bool focus_cancel = false, bool focus_confirm = false) {
    using namespace ftxui;
    const ButtonSpec confirm = ButtonSpecFromLabel(
        confirm_label, ButtonRole::Danger, ButtonVariant::AccentEdges, ButtonSize::Compact);
    const ButtonSpec cancel = ButtonSpecFromLabel(
        "Cancel", ButtonRole::Cancel, ButtonVariant::Minimal, ButtonSize::Compact);
    return vbox({
        text(" " + title + " ") | bold | color(theme.button_danger),
        separator() | color(theme.modal_border),
        paragraph(message) | color(theme.modal_text_color),
        hbox({
            filler(),
            RenderModalFlatButton(theme, cancel, focus_cancel) | reflect(cancel_box),
            text("  "),
            RenderModalFlatButton(theme, confirm, focus_confirm) | reflect(confirm_box),
            filler(),
        }),
    }) | size(WIDTH, EQUAL, 54) | borderStyled(HEAVY, theme.modal_border) |
        bgcolor(theme.modal_background) | clear_under;
}

inline ftxui::Element RenderDeleteConfirmationPopup(
    const Theme& theme, const std::string& title, const std::string& message,
    ftxui::Box& cancel_box, ftxui::Box& delete_box) {
    return RenderConfirmationPopup(theme, title, message, "Delete", cancel_box, delete_box);
}

} // namespace textlt
