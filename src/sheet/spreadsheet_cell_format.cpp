#include "sheet/spreadsheet_cell_format.hpp"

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

class CellFormatContent : public IModalContent {
public:
    CellFormatContent(int& category, std::string& code, const std::string& address)
        : category_(category), address_(address),
          choices_(ftxui::Radiobox(&kCategories, &category)),
          custom_(ClipboardController::MakeInput(&code, "Excel format code", {})),
          controls_(ftxui::Container::Vertical({choices_, ftxui::Maybe(custom_, [&category] {
              return category == static_cast<int>(NumberFormatCategory::Custom);
          })})) {}

    ftxui::Element Render() override {
        using namespace ftxui;
        return vbox({
            text((address_.find(':') == std::string::npos ? "Cell " : "Range ") + address_) | bold,
            choices_->Render(),
            category_ == static_cast<int>(NumberFormatCategory::Custom)
                ? hbox({text("Format code  "), custom_->Render() | flex}) : emptyElement(),
        });
    }

    ftxui::Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Format Cell"; }
    ModalSizePreference GetModalSizePreference() const override { return {42, 19}; }

private:
    int& category_;
    const std::string& address_;
    ftxui::Component choices_;
    ftxui::Component custom_;
    ftxui::Component controls_;
};

} // namespace

SpreadsheetCellFormatModal::SpreadsheetCellFormatModal(const Theme& theme,
    std::function<void(NumberFormat)> apply, std::function<void()> close)
    : window_(ftxui::Make<ModalWindow>(
        std::make_shared<CellFormatContent>(category_, code_, address_), &theme, close)) {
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
            apply(std::move(format));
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
    open_ = true;
    window_->TakeFocus();
}

} // namespace textlt
