#pragma once

#include <functional>
#include <string>
#include <utility>

#include "ftxui/component/component_options.hpp"
#include "ftxui/dom/elements.hpp"

#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

inline ftxui::ButtonOption MakePopupFlatButtonOption(
    std::string label,
    std::function<void()> on_click,
    const Theme* theme,
    ButtonRole role = ButtonRole::Default) {
    ButtonSpec base_spec = ButtonSpecFromLabel(
        std::move(label),
        role,
        ButtonVariant::Minimal,
        ButtonSize::Compact);

    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(base_spec);
    option.on_click = std::move(on_click);
    option.transform = [theme, base_spec = std::move(base_spec)](const ftxui::EntryState& state) {
        const Theme fallback_theme;
        const Theme& resolved_theme = theme ? *theme : fallback_theme;
        return RenderModalFlatButton(resolved_theme, base_spec, state.focused || state.active);
    };
    return option;
}

inline ftxui::ButtonOption MakePopupHeaderCloseButtonOption(
    std::function<void()> on_click, const Theme* theme) {
    ButtonSpec spec = ButtonSpecFromLabel(
        "■", ButtonRole::Cancel,
        ButtonVariant::ColoredBrackets, ButtonSize::Compact);
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = std::move(on_click);
    option.transform = [theme, spec = std::move(spec)](
                           const ftxui::EntryState& state) {
        const Theme fallback_theme;
        const Theme& resolved_theme = theme ? *theme : fallback_theme;
        return RenderModalFlatButton(
            resolved_theme, spec, state.focused || state.active);
    };
    return option;
}

inline ftxui::Element RenderEditorPopupInput(ftxui::Element input, const Theme& theme) {
    return input | ftxui::borderStyled(ftxui::LIGHT, theme.modal_border);
}

inline ftxui::Element RenderEditorPopup(std::string title, ftxui::Element close,
                                       ftxui::Element body, int width, const Theme& theme) {
    using namespace ftxui;
    const auto heading = hbox({
        text(" " + title + " ") | bold | color(theme.modal_border),
        filler(),
        std::move(close),
    }) | size(WIDTH, EQUAL, width);
    return window(heading, std::move(body) | size(WIDTH, EQUAL, width)) |
        bgcolor(theme.modal_background) | color(theme.modal_border);
}

} // namespace textlt
