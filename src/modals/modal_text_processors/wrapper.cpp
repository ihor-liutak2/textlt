TextProcessorsModal::TextProcessorsModal(
    const Theme* theme,
    TargetTextProvider target_text_provider,
    ReplaceTargetCallback replace_target_text,
    CopyCallback copy_text)
    : theme_(theme) {
    content_ = std::make_shared<TextProcessorsModalContent>(
        theme_,
        std::move(target_text_provider),
        std::move(replace_target_text),
        [this] { Close(); },
        std::move(copy_text));

    modal_ = std::make_shared<ModalWindow>(content_, theme_, [this] { Close(); });
    auto layers = ftxui::Container::Tab({
        modal_, content_->json_parameter_controls_, content_->json_report_controls_,
    }, &content_->json_popup_layer_);
    auto renderer = ftxui::Renderer(layers, [this] {
        using namespace ftxui;
        Element body = modal_->Render();
        if (content_->json_popup_layer_ == TextProcessorsModalContent::NoJsonPopup) return body;
        return dbox({body | center, content_->RenderJsonPopup() | clear_under | center});
    });
    view_ = ftxui::CatchEvent(renderer, [this](ftxui::Event event) {
        if (content_->json_popup_layer_ != TextProcessorsModalContent::NoJsonPopup) {
            return content_->HandleJsonPopupEvent(std::move(event));
        }
        if (HandleQuickEvent(event)) return true;
        if (open_ && event == ftxui::Event::Escape) {
            Close();
            return true;
        }
        return false;
    });
    modal_->SetBodyFrameScrolling(false);
    SetProcessorFooter();
}

void TextProcessorsModal::SetProcessorFooter() {
    modal_->SetFooterButtons({
        {"Apply", [this] {
            if (content_) {
                content_->ApplySelected();
            }
        }},
        {"Reload", [this] {
            if (content_) {
                content_->Reload();
            }
        }, ButtonRole::Cancel},
        {"Pin", [this] {
            if (content_) {
                content_->TogglePinned();
            }
        }, ButtonRole::Cancel},
        {"Add to Quick Panel", [this] {
            if (!content_->PromptForJsonParameters(content_->SelectedParser(), [this] { StartQuickAssignment(); })) {
                StartQuickAssignment();
            }
        }},
        {"Close", [this] { Close(); }},
    });
}

void TextProcessorsModal::StartQuickAssignment() {
    if (!content_->BeginQuickAssignment()) return;
    modal_->SetFooterButtons({
        {"Cancel", [this] {
            content_->CancelQuickAssignment();
            RestoreProcessorControls();
        }, ButtonRole::Cancel},
    }, 0, true);
    content_->GetMainComponent()->TakeFocus();
}

ftxui::Component TextProcessorsModal::View() const {
    return view_;
}

void TextProcessorsModal::Open(QuickFileKind file_kind) {
    open_ = true;
    if (content_) {
        content_->SetTheme(theme_);
        content_->Open(file_kind);
        RestoreProcessorControls();
    }
    if (modal_) {
        modal_->SetTheme(theme_);
    }
}

void TextProcessorsModal::OpenQuick(bool use_paragraph, QuickFileKind file_kind) {
    open_ = true;
    content_->SetTheme(theme_);
    modal_->SetTheme(theme_);
    content_->OpenQuick(use_paragraph, file_kind);
    modal_->SetFooterButtons({
        {"Remove", [this] { content_->PromptRemoveQuick(); }, ButtonRole::Danger},
        {"Close", [this] { Close(); }},
    }, 1, true);
    content_->GetMainComponent()->TakeFocus();
}

void TextProcessorsModal::Close() {
    open_ = false;
    if (content_) {
        content_->Close();
    }
}

bool TextProcessorsModal::IsOpen() const {
    return open_;
}

void TextProcessorsModal::RestoreProcessorControls() {
    SetProcessorFooter();
    content_->GetMainComponent()->TakeFocus();
}

bool TextProcessorsModal::HandleQuickEvent(ftxui::Event event) {
    if (!open_) return false;
    const bool assigning = content_->AssigningQuickSlot();
    const bool handled = content_->HandleQuickKey(std::move(event));
    if (assigning && !content_->AssigningQuickSlot()) RestoreProcessorControls();
    return handled;
}

bool TextProcessorsModal::OnEvent(ftxui::Event event) {
    return open_ && view_->OnEvent(std::move(event));
}

} // namespace textlt
