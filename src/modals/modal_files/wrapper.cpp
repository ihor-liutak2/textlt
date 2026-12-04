FilesModal::FilesModal(
    const Theme* theme,
    FileManager* file_manager,
    StartDirectoryProvider start_directory_provider,
    FavoriteDirectoriesProvider favorite_directories_provider,
    FavoriteDirectoryCallback on_add_favorite_directory,
    FavoriteDirectoryCallback on_remove_favorite_directory,
    CopyPathCallback on_copy_path,
    ConfirmPathCallback on_confirm_path,
    FilesChangedCallback on_files_changed)
    : theme_(theme) {
    content_ = std::make_shared<FilesModalContent>(
        theme_,
        file_manager,
        std::move(start_directory_provider),
        std::move(favorite_directories_provider),
        std::move(on_add_favorite_directory),
        std::move(on_remove_favorite_directory),
        std::move(on_copy_path),
        std::move(on_confirm_path),
        [this] { Close(); },
        std::move(on_files_changed));

    modal_ = std::make_shared<ModalWindow>(content_, theme_, [this] { Close(); });
    modal_->SetBodyFrameScrolling(false);
    modal_->SetFooterSeparatorVisible(false);
    RebuildFooterButtons();
}

ftxui::Component FilesModal::View() const {
    return modal_;
}

void FilesModal::Open(
    FilesModalMode mode,
    const std::filesystem::path& start_path,
    std::string suggested_file_name) {
    open_ = true;
    if (content_) {
        content_->SetTheme(theme_);
        content_->Open(mode, start_path, std::move(suggested_file_name));
        content_->GetMainComponent()->TakeFocus();
    }
    if (modal_) {
        modal_->SetTheme(theme_);
        RebuildFooterButtons();
        modal_->RefreshChildren();
    }
}

void FilesModal::Close() {
    open_ = false;
    if (content_) {
        content_->Close();
    }
}

bool FilesModal::IsOpen() const {
    return open_;
}

bool FilesModal::OnEvent(ftxui::Event event) {
    if (!open_ || !modal_) {
        return false;
    }

    if (content_ && content_->HasOpenContextMenu()) {
        return content_->HandleEvent(std::move(event));
    }

    // The focused filename/path input consumes Escape before ModalWindow can
    // see it. Let Escape close the picker unless a confirmation popup is open,
    // in which case FilesModalContent handles it as a popup cancellation.
    if (event == ftxui::Event::Escape) {
        if (content_ && content_->HasPendingOperation()) {
            return content_->HandleEvent(std::move(event));
        }
        Close();
        return true;
    }

    if (content_ && event.is_mouse() &&
        event.mouse().button == ftxui::Mouse::Right &&
        event.mouse().motion == ftxui::Mouse::Pressed &&
        content_->HandleEvent(event)) {
        return true;
    }

    if (content_ && event.is_mouse()) {
        const bool modal_handled = modal_->OnEvent(event);
        if (content_->HandleEvent(std::move(event))) {
            return true;
        }
        return modal_handled;
    }

    if (content_ && content_->GetMainComponent()->Focused() && content_->HandleEvent(event)) {
        return true;
    }

    return modal_->OnEvent(std::move(event));
}

void FilesModal::RebuildFooterButtons() {
    if (!modal_ || !content_) {
        return;
    }

    const auto operations_available = [this] { return !content_->HasPendingOperation(); };
    std::vector<ModalWindow::FooterButton> buttons = {
        {"Add Dir", [this] { content_->AddCurrentDirectoryToFavorites(); },
            ButtonRole::Primary, operations_available},
        {"Refresh", [this] { content_->Refresh(); },
            ButtonRole::Navigation, operations_available},
        {"Copy Path", [this] { content_->CopySelectedPathText(); },
            ButtonRole::Navigation, operations_available},
    };
    const size_t directory_action_count = buttons.size();

    if (content_->IsFileActionMode()) {
        buttons.push_back({content_->FooterActionLabel(content_->mode_),
            [this] { content_->ConfirmSelected(); }, ButtonRole::Default, operations_available});
    }
    if (content_->mode_ == FilesModalMode::Open) {
        buttons.push_back({content_->FooterActionLabel(FilesModalMode::OpenFolder),
            [this] { content_->ConfirmSelected(FilesModalMode::OpenFolder); },
            ButtonRole::Default, operations_available});
    }
    buttons.push_back({"Close", [this] { Close(); }});
    modal_->SetFooterButtons(std::move(buttons), directory_action_count);
}
