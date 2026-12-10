#include "sheet/spreadsheet_view_settings.hpp"

#include <charconv>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "modals/modal_window.hpp"

namespace textlt {
namespace {

class ViewSettingsFields : public ftxui::ComponentBase {
public:
    explicit ViewSettingsFields(ftxui::Components fields)
        : last_field_(static_cast<int>(fields.size()) - 1) {
        Add(ftxui::Container::Vertical(std::move(fields), &focused_field_));
    }

    bool OnEvent(ftxui::Event event) override {
        // Let the modal move focus to its footer at the ends of the form.
        if ((event == ftxui::Event::Tab && focused_field_ == last_field_) ||
            (event == ftxui::Event::TabReverse && focused_field_ == 0)) return false;
        return ChildAt(0)->OnEvent(event);
    }

private:
    int focused_field_ = 0;
    int last_field_;
};

class SpreadsheetViewSettingsContent : public IModalContent {
public:
    SpreadsheetViewSettingsContent(SpreadsheetViewOptions& options, std::string& width, const std::string& error)
        : error_(error) {
        using namespace ftxui;
        const auto input = ClipboardController::MakeInput(&width, "From sheet", {});
        controls_ = Make<ViewSettingsFields>(Components{
            Checkbox("Show vertical gridlines", &options.vertical_gridlines),
            Checkbox("Show horizontal gridlines", &options.horizontal_gridlines),
            Checkbox("Use dotted gridlines", &options.dotted_gridlines),
            Checkbox("Show row headers", &options.show_row_headers),
            Checkbox("Show column headers", &options.show_column_headers),
            Checkbox("Show formulas in cells", &options.show_formulas),
            Renderer(input, [input] {
                return hbox({text("Default column width  "), input->Render() | flex});
            }),
        });
    }

    ftxui::Element Render() override {
        using namespace ftxui;
        return vbox({controls_->Render(), error_.empty() ? emptyElement() : text(error_)});
    }
    ftxui::Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Spreadsheet View Settings"; }
    ModalSizePreference GetModalSizePreference() const override { return {44, 14}; }

private:
    const std::string& error_;
    ftxui::Component controls_;
};

} // namespace

SpreadsheetViewSettingsModal::SpreadsheetViewSettingsModal(const Theme& theme,
    std::function<void(SpreadsheetViewOptions)> apply, std::function<void()> close)
    : window_(ftxui::Make<ModalWindow>(
        std::make_shared<SpreadsheetViewSettingsContent>(options_, column_width_, error_), &theme, close)) {
    window_->SetCycleBodyWithFooter(true);
    window_->SetFooterButtons({
        {"Reset", [this] {
            options_ = defaults_;
            column_width_.clear();
            error_.clear();
        }, ButtonRole::Default, {}},
        {"Apply", [this, apply = std::move(apply), close] {
            options_.default_column_width.reset();
            if (!column_width_.empty()) {
                int width = 0;
                const auto end = column_width_.data() + column_width_.size();
                const auto parsed = std::from_chars(column_width_.data(), end, width);
                if (parsed.ec != std::errc{} || parsed.ptr != end ||
                    width < Sheet::kMinColumnWidth || width > Sheet::kMaxColumnWidth) {
                    error_ = "Enter a width from " + std::to_string(Sheet::kMinColumnWidth) + " to " +
                        std::to_string(Sheet::kMaxColumnWidth) + ".";
                    return;
                }
                options_.default_column_width = width;
            }
            apply(options_);
            close();
        }, ButtonRole::Primary, {}},
        {"Cancel", std::move(close), ButtonRole::Default, {}},
    }, 1);
}

ftxui::Component SpreadsheetViewSettingsModal::View() const { return window_; }

void SpreadsheetViewSettingsModal::Open(SpreadsheetViewOptions options, SpreadsheetViewOptions defaults) {
    options_ = options;
    defaults_ = defaults;
    column_width_ = options.default_column_width ? std::to_string(*options.default_column_width) : "";
    error_.clear();
    open_ = true;
    window_->TakeFocus();
}

} // namespace textlt
