#include "sheet/spreadsheet_view_settings.hpp"

#include <utility>

#include "modals/modal_window.hpp"

namespace textlt {
namespace {

class SpreadsheetViewSettingsContent : public IModalContent {
public:
    explicit SpreadsheetViewSettingsContent(SpreadsheetViewOptions& options)
        : controls_(ftxui::Container::Vertical({
            ftxui::Checkbox("Show vertical gridlines", &options.vertical_gridlines),
            ftxui::Checkbox("Show horizontal gridlines", &options.horizontal_gridlines),
            ftxui::Checkbox("Use dotted gridlines", &options.dotted_gridlines),
        })) {}

    ftxui::Element Render() override { return controls_->Render(); }
    ftxui::Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Spreadsheet View Settings"; }
    ModalSizePreference GetModalSizePreference() const override { return {40, 9}; }

private:
    ftxui::Component controls_;
};

} // namespace

SpreadsheetViewSettingsModal::SpreadsheetViewSettingsModal(const Theme& theme,
    std::function<void(SpreadsheetViewOptions)> apply, std::function<void()> close)
    : window_(ftxui::Make<ModalWindow>(
        std::make_shared<SpreadsheetViewSettingsContent>(options_), &theme, close)) {
    window_->SetFooterButtons({
        {"Apply", [this, apply = std::move(apply), close] {
            apply(options_);
            close();
        }, ButtonRole::Primary, {}},
        {"Cancel", std::move(close), ButtonRole::Default, {}},
    });
}

ftxui::Component SpreadsheetViewSettingsModal::View() const { return window_; }

void SpreadsheetViewSettingsModal::Open(SpreadsheetViewOptions options) {
    options_ = options;
    open_ = true;
    window_->TakeFocus();
}

} // namespace textlt
