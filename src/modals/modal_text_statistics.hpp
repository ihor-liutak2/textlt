#pragma once

#include <functional>
#include <memory>
#include <string_view>

#include "modal_window.hpp"

namespace textlt {

class TextStatisticsContent;

class TextStatisticsModal {
public:
    TextStatisticsModal(const Theme* theme, std::function<void()> on_close);

    ftxui::Component View() const { return window_; }
    void SetText(std::string_view document, std::string_view selection);

private:
    std::shared_ptr<TextStatisticsContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
