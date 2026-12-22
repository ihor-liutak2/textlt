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
    modal_->SetMaximizeEnabled(true);
    modal_->SetBodyFrameScrolling(false);
    modal_->SetFooterSeparatorVisible(false);
    view_ = ftxui::Renderer(modal_, [this] {
        content_->split_view_ = modal_->IsMaximized();
        if (content_->split_view_ && content_->other_panel_.directory.empty()) {
            auto& panel = content_->other_panel_;
            panel.directory = content_->current_directory_;
            panel.entries = content_->entries_;
            panel.tabs.push_back({panel.directory, {}, {}});
            panel.sort = content_->sort_column_;
            panel.ascending = content_->sort_ascending_;
        }
        const int normal_height = content_->IsSaveLikeMode() ? 37 : 34;
        const int terminal_height = ftxui::Terminal::Size().dimy;
        const int height = modal_->IsMaximized() ? terminal_height : std::min(normal_height, terminal_height);
        content_->visible_entry_rows_ = std::max(1, kVisibleEntryRows + height - normal_height);
        const int last_offset = std::max(0, static_cast<int>(content_->entries_.size()) -
                                            content_->visible_entry_rows_);
        content_->scroll_offset_ = std::min(content_->scroll_offset_, last_offset);
        return modal_->Render();
    });
    // Handle list gestures before focus or header buttons route events to a child.
    view_ = ftxui::CatchEvent(view_, [this](ftxui::Event event) {
        if (content_->HasOpenContextMenu()) return content_->HandleEvent(event);
        return event.is_mouse() && !content_->HasPendingOperation() &&
               content_->HandleBrowserMouse(event);
    });
    RebuildFooterButtons();
}

ftxui::Component FilesModal::View() const {
    return view_;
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
        {"Open in new tab", [this] {
            content_->LoadDirectory(content_->current_directory_, static_cast<int>(content_->tabs_.size()));
        }, ButtonRole::Navigation, operations_available},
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
