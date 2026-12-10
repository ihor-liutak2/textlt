#include "sheet/spreadsheet_rename.hpp"

#include <exception>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "modals/modal_window.hpp"

namespace textlt {
namespace {

class RenameContent : public IModalContent {
public:
    RenameContent(ftxui::Component input, const std::string& error)
        : input_(std::move(input)), error_(error) {}

    ftxui::Component GetMainComponent() override { return input_; }
    std::string GetTitle() override { return "Rename Sheet"; }
    ModalSizePreference GetModalSizePreference() const override { return {52, 10}; }
    ftxui::Element Render() override {
        using namespace ftxui;
        return vbox({hbox({text("Name  "), input_->Render() | flex}),
            error_.empty() ? emptyElement() : paragraph(error_)});
    }

private:
    ftxui::Component input_;
    const std::string& error_;
};

} // namespace

SpreadsheetRenameModal::SpreadsheetRenameModal(const Theme& theme, std::function<void()> close)
    : close_(std::move(close)) {
    ftxui::InputOption options;
    options.multiline = false;
    options.on_change = [this] { error_.clear(); };
    options.on_enter = [this] { Submit(); };
    input_ = ClipboardController::MakeInput(&name_, "Worksheet name", options);
    window_ = ftxui::Make<ModalWindow>(std::make_shared<RenameContent>(input_, error_), &theme, close_);
    window_->SetCycleBodyWithFooter(true);
    window_->SetFooterButtons({
        {"Rename", [this] { Submit(); }, ButtonRole::Primary, {}},
        {"Cancel", close_, ButtonRole::Default, {}},
    });
}

ftxui::Component SpreadsheetRenameModal::View() const { return window_; }

void SpreadsheetRenameModal::Open(std::string name, Apply apply) {
    name_ = std::move(name);
    error_.clear();
    apply_ = std::move(apply);
    input_->TakeFocus();
}

void SpreadsheetRenameModal::Close() {
    apply_ = {};
}

void SpreadsheetRenameModal::Submit() {
    if (!apply_) return;
    try {
        apply_(name_);
    } catch (const std::exception& failure) {
        error_ = failure.what();
        input_->TakeFocus();
        return;
    }
    close_();
}

} // namespace textlt
