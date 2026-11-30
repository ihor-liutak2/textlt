#pragma once

#include <functional>
#include <utility>

#include "ftxui/component/component.hpp"
#include "ftxui/component/component_options.hpp"
#include "ftxui/dom/elements.hpp"
#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

inline ftxui::Component MakeFileOperationCloseButton(
    std::function<const Theme*()> theme, std::function<void()> close) {
    ButtonSpec spec = ButtonSpecFromLabel("■", ButtonRole::Cancel);
    spec.caption = "■";
    spec.variant = ButtonVariant::ColoredBrackets;
    spec.size = ButtonSize::Normal;
    auto option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = std::move(close);
    option.transform = [theme = std::move(theme), spec](const ftxui::EntryState& state) {
        const Theme* current = theme();
        return RenderButton(current ? *current : FallbackTheme(),
            spec, state.focused || state.active);
    };
    return ftxui::Button(option);
}

inline ftxui::Element RenderFileOperationPopup(const Theme& theme,
    ftxui::Element title, ftxui::Element close, ftxui::Element body,
    int min_width, int max_width) {
    using namespace ftxui;
    return window(hbox({std::move(title) | bold, filler(), std::move(close)}),
               std::move(body)) |
        size(WIDTH, GREATER_THAN, min_width) |
        size(WIDTH, LESS_THAN, max_width) |
        bgcolor(theme.modal_input_bg) | color(theme.modal_input_fg) | clear_under;
}

inline ftxui::Element CenterFileOperationPopup(ftxui::Element base, ftxui::Element popup) {
    using namespace ftxui;
    return dbox({std::move(base), vbox({
        filler(), hbox({filler(), std::move(popup), filler()}), filler(),
    })});
}

} // namespace textlt
