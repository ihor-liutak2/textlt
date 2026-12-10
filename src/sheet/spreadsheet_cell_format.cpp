#include "sheet/spreadsheet_cell_format.hpp"

#include <charconv>
#include <utility>
#include <vector>

#include "editor/clipboard_controller.hpp"
#include "modals/modal_window.hpp"

namespace textlt {
namespace {

const std::vector<std::string> kCategories{
    "General", "Number", "Currency", "Accounting", "Date", "Time",
    "Percentage", "Fraction", "Scientific", "Text", "Custom",
};

const std::vector<std::string> kSides{"Left", "Right", "Top", "Bottom"};
const std::vector<std::string> kStyles{"None", "Thin", "Medium", "Dashed", "Dotted", "Thick", "Double", "Hairline",
    "Medium dashed", "Dash dot", "Medium dash dot", "Dash dot dot", "Medium dash dot dot", "Slanted dash dot"};

class CellFormatContent : public IModalContent {
public:
    CellFormatContent(int& category, std::string& code, const std::string& address, bool& edit_border,
        int& side, int& style, std::string& color, const std::string& error)
        : category_(category), address_(address), edit_border_(edit_border), error_(error),
          choices_(ftxui::Radiobox(&kCategories, &category)),
          custom_(ClipboardController::MakeInput(&code, "Excel format code", {})),
          border_(ftxui::Checkbox("Set border", &edit_border)),
          side_(ftxui::Dropdown(&kSides, &side)), style_(ftxui::Dropdown(&kStyles, &style)),
          color_(ClipboardController::MakeInput(&color, "RRGGBB (optional)", {})),
          controls_(ftxui::Container::Vertical({choices_, ftxui::Maybe(custom_, [&category] {
              return category == static_cast<int>(NumberFormatCategory::Custom);
          }), ftxui::Maybe(border_, SpreadsheetSession::NativeAvailable),
          ftxui::Maybe(ftxui::Container::Vertical({side_, style_, color_}), [&edit_border] { return edit_border; })})) {}

    ftxui::Element Render() override {
        using namespace ftxui;
        return vbox({
            text((address_.find(':') == std::string::npos ? "Cell " : "Range ") + address_) | bold,
            choices_->Render(),
            category_ == static_cast<int>(NumberFormatCategory::Custom)
                ? hbox({text("Format code  "), custom_->Render() | flex}) : emptyElement(),
            SpreadsheetSession::NativeAvailable() ? border_->Render() : emptyElement(),
            edit_border_ ? hbox({text("Side  "), side_->Render() | flex, text("  Style  "), style_->Render() | flex})
                : emptyElement(),
            edit_border_ ? hbox({text("Color  "), color_->Render() | flex}) : emptyElement(),
            error_.empty() ? emptyElement() : text(error_),
        });
    }

    ftxui::Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Format Cell"; }
    ModalSizePreference GetModalSizePreference() const override { return {46, 23}; }

private:
    int& category_;
    const std::string& address_;
    bool& edit_border_;
    const std::string& error_;
    ftxui::Component choices_;
    ftxui::Component custom_, border_, side_, style_, color_;
    ftxui::Component controls_;
};

} // namespace

SpreadsheetCellFormatModal::SpreadsheetCellFormatModal(const Theme& theme,
    std::function<void(NumberFormat, std::optional<CellBorderEdit>)> apply, std::function<void()> close)
    : window_(ftxui::Make<ModalWindow>(
        std::make_shared<CellFormatContent>(category_, code_, address_, edit_border_, side_, style_, color_, error_),
        &theme, close)) {
    window_->SetFooterButtons({
        {"Apply", [this, apply = std::move(apply), close] {
            auto category = static_cast<NumberFormatCategory>(category_);
            auto format = PresetFormat(category);
            if (category == NumberFormatCategory::Custom) {
                format = code_.empty() && FormatCategory(original_) == category
                    ? original_ : NumberFormat{0, code_};
            } else if (category == FormatCategory(original_)) {
                format = original_;
            }
            std::optional<CellBorderEdit> border;
            if (edit_border_) {
                uint32_t color = 0;
                if (!color_.empty()) {
                    const auto* first = color_.data() + (color_.front() == '#');
                    const auto* end = color_.data() + color_.size();
                    const auto parsed = std::from_chars(first, end, color, 16);
                    if (end - first != 6 || parsed.ec != std::errc{} || parsed.ptr != end) {
                        error_ = "Enter a six-digit RGB color.";
                        return;
                    }
                    color |= 0xFF000000;
                }
                border = CellBorderEdit{static_cast<CellSide>(side_), {style_, color}};
            }
            apply(std::move(format), border);
            close();
        }, ButtonRole::Primary, {}},
        {"Cancel", std::move(close), ButtonRole::Default, {}},
    });
}

ftxui::Component SpreadsheetCellFormatModal::View() const { return window_; }

void SpreadsheetCellFormatModal::Open(NumberFormat format, std::string address) {
    category_ = static_cast<int>(FormatCategory(format));
    code_ = format.code;
    address_ = std::move(address);
    original_ = std::move(format);
    edit_border_ = false;
    side_ = 0;
    style_ = 1;
    color_.clear();
    error_.clear();
    open_ = true;
    window_->TakeFocus();
}

} // namespace textlt
