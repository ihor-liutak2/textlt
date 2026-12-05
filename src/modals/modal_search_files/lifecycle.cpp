void SearchFilesModalContent::Open() {
    LoadFilters();
    RebuildFilterLabels();
    SyncFilterInputsFromSelection();

    const auto previous_root = current_root_path_;
    BuildDirectoryChoices();
    RestoreSelectedDirectoriesForCurrentRoot();
    RefreshDirectoryLabels();

    if (previous_root != current_root_path_) {
        completed_search_.reset();
        summary_ = {};
        RebuildResultLabels();
    }

    options_panel_ = Scope;
    search_panel_ = Results;
    SelectTab(Search);
}

void SearchFilesModalContent::SelectTab(int tab_index) {
    selected_tab_ = tab_index;
    status_.clear();
    last_clicked_filter_ = -1;
    last_clicked_result_ = -1;
    last_clicked_directory_ = -1;

    if (tab_index == Search) {
        search_panel_ = Results;
        query_input_->TakeFocus();
    } else {
        ShowScopeOptions();
    }
}

void SearchFilesModalContent::ShowMaskEditor() {
    options_panel_ = Masks;
    status_.clear();
    last_clicked_filter_ = -1;
    selected_filter_ = static_cast<int>(selected_mask_set_);
    SyncFilterInputsFromSelection();
    filter_menu_->TakeFocus();
}

void SearchFilesModalContent::ShowScopeOptions() {
    options_panel_ = Scope;
    status_.clear();
    mask_picker_button_->TakeFocus();
}

bool SearchFilesModalContent::HandleFocusEvent(ftxui::Event event) {
    using namespace ftxui;
    if (event == Event::Escape && selected_tab_ == Search && search_panel_ == History) {
        ToggleHistory();
        return true;
    }
    if (event == Event::Escape && selected_tab_ == Options && options_panel_ == Masks) {
        ShowScopeOptions();
        return true;
    }
    if (event != Event::Tab && event != Event::TabReverse) {
        return false;
    }

    Components controls = {options_tab_button_, search_tab_button_};
    const auto add_actions = [&controls](const Component& actions) {
        for (size_t i = 0; i < actions->ChildCount(); ++i) {
            controls.push_back(actions->ChildAt(i));
        }
    };
    if (selected_tab_ == Search) {
        controls.insert(controls.end(), {
            query_input_, search_target_button_, run_search_button_, history_button_,
            search_paste_button_, search_clear_button_,
        });
        if (search_panel_ == History && !history_.empty()) {
            controls.push_back(history_menu_);
        }
        if (search_panel_ == Results && !summary_.matches.empty()) {
            controls.push_back(result_menu_);
            add_actions(result_actions_);
        }
    } else if (options_panel_ == Masks) {
        controls.insert(controls.end(), {
            back_to_scope_button_, filter_menu_, filter_name_input_component_,
            filter_value_input_component_,
        });
        add_actions(mask_actions_);
    } else {
        controls.insert(controls.end(), {
            mask_picker_button_, context_before_input_component_, context_after_input_component_,
            toggle_directory_button_, all_directories_button_, none_directories_button_,
        });
        if (!directories_.empty()) {
            controls.push_back(directory_menu_);
        }
    }

    const auto current = std::find_if(controls.begin(), controls.end(), [](const auto& control) {
        return control->Focused();
    });
    const auto direction = event == Event::Tab ? 1 : -1;
    const auto count = static_cast<std::ptrdiff_t>(controls.size());
    const auto index = current == controls.end() ? 0
        : (current - controls.begin() + direction + count) % count;
    controls[static_cast<size_t>(index)]->TakeFocus();
    return true;
}

ModalSizePreference SearchFilesModalContent::GetModalSizePreference() const {
    const auto terminal = ftxui::Terminal::Size();
    return {std::min(terminal.dimx, 118), std::min(terminal.dimy, 34)};
}

ftxui::Element SearchFilesModalContent::RenderTitle() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return text(" " + GetTitle() + " ") | bold | color(theme.modal_accent);
}

ftxui::Element SearchFilesModalContent::RenderHeaderRow() {
    return ftxui::hbox({options_tab_button_->Render(), search_tab_button_->Render()});
}

ftxui::Element SearchFilesModalContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto terminal = Terminal::Size();

    auto body = selected_tab_ == Search ? RenderSearchTab()
        : options_panel_ == Scope ? RenderOptionsTab() : RenderMaskEditor();
    Elements rows = {RenderHeaderRow()};
    if (terminal.dimy >= 22) {
        rows.push_back(text(""));
    }
    rows.push_back(std::move(body) | flex);
    if (!status_.empty()) {
        rows.push_back(text(status_) | color(theme.modal_text_color) | dim);
    }
    if (terminal.dimy >= 26) {
        rows.push_back(text(""));
    }

    const std::string padding(terminal.dimx >= 64 ? 2 : 1, ' ');
    return hbox({text(padding), vbox(std::move(rows)) | flex, text(padding)}) |
        bgcolor(theme.modal_background) | color(theme.modal_foreground);
}

ftxui::Element SearchFilesModalContent::RenderActions(const ftxui::Component& actions) const {
    ftxui::Elements row;
    for (size_t i = 0; i < actions->ChildCount(); ++i) {
        row.push_back(actions->ChildAt(i)->Render());
    }
    return ftxui::hbox(std::move(row));
}
