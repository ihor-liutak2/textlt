SearchFilesModalContent::SearchFilesModalContent(
    const Theme* theme,
    RootProvider root_provider,
    OpenMatchCallback on_open,
    ReadClipboardCallback read_clipboard,
    WriteClipboardCallback write_clipboard,
    CloseCallback on_close)
    : theme_(theme),
        root_provider_(std::move(root_provider)),
        on_open_(std::move(on_open)),
        read_clipboard_(std::move(read_clipboard)),
        write_clipboard_(std::move(write_clipboard)),
        on_close_(std::move(on_close)) {
    LoadFilters();

    RebuildFilterLabels();
    SyncFilterInputsFromSelection();

    options_tab_button_ = MakeTabButton("Options", Options);
    search_tab_button_ = MakeTabButton("Search", Search);

    ftxui::InputOption query_option;
    query_option.multiline = false;
    query_option.on_enter = [this] { ExecuteSearch(); };
    query_option.cursor_position = &query_cursor_position_;
    query_option.transform = [this](ftxui::InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return theme.InputTransform(std::move(state));
    };
    query_input_ = ClipboardController::MakeInput(&query_, "text to search", query_option);
    search_paste_button_ = MakeTextButton("Paste", [this] { PasteSearchQuery(); });
    search_clear_button_ = MakeTextButton("Clear", [this] { ClearSearchQuery(); });

    ftxui::ButtonOption target_option = ftxui::ButtonOption::Simple();
    target_option.on_click = [this] {
        search_target_ = search_target_ == FileSearchTarget::Content
            ? FileSearchTarget::Filename : FileSearchTarget::Content;
    };
    target_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        const auto spec = ButtonSpecFromLabel(
            std::string(SearchTargetLabel(search_target_)) + " ⇄", ButtonRole::Toggle);
        return RenderModalFlatButton(theme, spec, state.focused);
    };
    search_target_button_ = ftxui::Button(std::move(target_option));
    run_search_button_ = MakeTextButton("Search", [this] { ExecuteSearch(); });
    history_button_ = MakeTextButton("History", [this] { ToggleHistory(); });

    ftxui::MenuOption history_option = ftxui::MenuOption::Vertical();
    history_option.on_enter = [this] { RecallSearch(); };
    history_option.entries_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        auto row = ftxui::text(state.label) | ftxui::xflex |
            ftxui::reflect(history_row_boxes_[static_cast<size_t>(state.index)]);
        return state.focused || state.active
            ? row | ftxui::bgcolor(theme.modal_selected_item_bg) |
                ftxui::color(theme.modal_selected_item_fg)
            : row | ftxui::color(theme.modal_text_color);
    };
    history_menu_ = ftxui::Menu(&history_labels_, &selected_history_, history_option);
    history_list_component_ = ftxui::CatchEvent(history_menu_, [this](ftxui::Event event) {
        return HandleHistoryMouseEvent(std::move(event));
    });

    mask_picker_button_ = MakeTextButton("Choose Mask", [this] { ShowMaskEditor(); });
    back_to_scope_button_ = MakeTextButton("Back to Options", [this] { ShowScopeOptions(); });

    ftxui::MenuOption filter_option = ftxui::MenuOption::Vertical();
    filter_option.on_change = [this] {
        SyncFilterInputsFromSelection();
    };
    filter_option.on_enter = [this] { ApplySelectedFilter(); };
    filter_option.entries_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();

        ftxui::Element row = ftxui::text(TrimForDisplay(state.label, 42)) |
            ftxui::xflex | ftxui::reflect(filter_row_boxes_[static_cast<size_t>(state.index)]);
        if (state.focused || state.active) {
            return row |
            ftxui::bgcolor(theme.modal_selected_item_bg) |
            ftxui::color(theme.modal_selected_item_fg) |
            ftxui::bold;
        }

        return row | ftxui::color(theme.modal_text_color);
    };

    filter_menu_ = ftxui::Menu(&filter_labels_, &selected_filter_, filter_option);
    filter_list_component_ = ftxui::CatchEvent(filter_menu_, [this](ftxui::Event event) {
        return HandleFilterMouseEvent(std::move(event));
    });

    ftxui::InputOption filter_name_option;
    filter_name_option.multiline = false;
    filter_name_option.on_enter = [this] {
        UpdateSelectedFilterFromInputs();
    };
    filter_name_option.transform = [this](ftxui::InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return theme.InputTransform(std::move(state));
    };
    filter_name_input_component_ =
    ClipboardController::MakeInput(&filter_name_input_, "filter name", filter_name_option);

    ftxui::InputOption filter_value_option;
    filter_value_option.multiline = false;
    filter_value_option.on_enter = [this] {
        UpdateSelectedFilterFromInputs();
    };
    filter_value_option.transform = [this](ftxui::InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return theme.InputTransform(std::move(state));
    };
    filter_value_input_component_ =
    ClipboardController::MakeInput(&filter_value_input_, "file masks", filter_value_option);

    context_before_input_component_ = ClipboardController::WithPaste(ftxui::Make<ContextInput>(
        context_before_, theme_), false);
    context_after_input_component_ = ClipboardController::WithPaste(ftxui::Make<ContextInput>(
        context_after_, theme_), false);

    ftxui::MenuOption directory_option = ftxui::MenuOption::Vertical();
    directory_option.entries_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();

        auto row = ftxui::text(state.label) | ftxui::xflex |
            ftxui::reflect(directory_row_boxes_[static_cast<size_t>(state.index)]);
        if (state.focused || state.active) {
            return row |
                ftxui::bgcolor(theme.modal_selected_item_bg) |
                ftxui::color(theme.modal_selected_item_fg);
        }

        return row | ftxui::color(theme.modal_text_color);
    };
    directory_menu_ =
        ftxui::Menu(&directory_labels_, &selected_directory_, directory_option);

    directory_list_component_ = ftxui::CatchEvent(directory_menu_, [this](ftxui::Event event) {
        if (event == ftxui::Event::Character(" ") && directory_menu_->Focused()) {
            ToggleSelectedDirectory();
            return true;
        }
        return HandleDirectoryMouseEvent(std::move(event));
    });

    toggle_directory_button_ = MakeTextButton("Toggle", [this] { ToggleSelectedDirectory(); });
    all_directories_button_ = MakeTextButton("All", [this] { SelectAllDirectories(); });
    none_directories_button_ = MakeTextButton("None", [this] { ClearDirectorySelection(); });

    result_actions_ = ftxui::Container::Horizontal({
        MakeTextButton("Open", [this] { OpenSelectedMatch(); }),
        MakeTextButton("Copy Text", [this] { CopyResultText(); }),
        MakeTextButton("Copy Paths", [this] { CopyResultPaths(); }),
    });
    mask_actions_ = ftxui::Container::Horizontal({
        MakeTextButton("Use Mask", [this] { ApplySelectedFilter(); }),
        MakeTextButton("Add", [this] { AddFilter(); }),
        MakeTextButton("Delete", [this] { DeleteFilter(); }),
        MakeTextButton("Save", [this] { SaveFilters(); }),
    });

    ftxui::MenuOption result_option = ftxui::MenuOption::Vertical();
        result_option.entries_option.transform = [this](const ftxui::EntryState& state) {
            const Theme& theme = theme_ ? *theme_ : FallbackTheme();

            ftxui::Element row = ftxui::text(state.label) |
                ftxui::xflex | ftxui::reflect(result_row_boxes_[static_cast<size_t>(state.index)]);
            if (state.focused || state.active) {
                return row |
                    ftxui::bgcolor(theme.modal_selected_item_bg) |
                    ftxui::color(theme.modal_selected_item_fg) |
                    ftxui::bold;
            }

            return row | ftxui::color(theme.modal_foreground);
        };

    result_menu_ = ftxui::Menu(&result_labels_, &selected_result_, result_option);

    result_list_component_ = ftxui::CatchEvent(
        result_menu_,
        [this](ftxui::Event event) {
            if (result_menu_->Focused() && event == ftxui::Event::Return) {
                OpenSelectedMatch();
                return true;
            }

            if (result_menu_->Focused() &&
                (event == ftxui::Event::PageDown || event == ftxui::Event::PageUp)) {
                MoveResultSelection(event == ftxui::Event::PageDown ? 10 : -10);
                return true;
            }

            return HandleResultsMouseEvent(std::move(event));
        });

    auto scope = ftxui::Container::Vertical({
        mask_picker_button_,
        context_before_input_component_,
        context_after_input_component_,
        toggle_directory_button_,
        all_directories_button_,
        none_directories_button_,
        directory_list_component_,
    });
    auto masks = ftxui::Container::Vertical({
        back_to_scope_button_,
        filter_list_component_,
        filter_name_input_component_,
        filter_value_input_component_,
        mask_actions_,
    });
    auto search = ftxui::Container::Vertical({
        query_input_,
        search_target_button_,
        run_search_button_,
        history_button_,
        search_paste_button_,
        search_clear_button_,
        ftxui::Container::Tab({
            ftxui::Maybe(result_list_component_, [this] { return !summary_.matches.empty(); }),
            ftxui::Maybe(history_list_component_, [this] { return !history_.empty(); }),
        }, &search_panel_),
        ftxui::Maybe(result_actions_, [this] {
            return search_panel_ == Results && !summary_.matches.empty();
        }),
    });
    container_ = ftxui::CatchEvent(
        ftxui::Container::Vertical({
            options_tab_button_,
            search_tab_button_,
            ftxui::Container::Tab({
                ftxui::Container::Tab({scope, masks}, &options_panel_),
                search,
            }, &selected_tab_),
        }),
        [this](ftxui::Event event) { return HandleFocusEvent(std::move(event)); });
}

ftxui::Component SearchFilesModalContent::MakeTextButton(
    std::string label,
    std::function<void()> on_click) {
    ButtonSpec spec = SearchButtonSpec(std::move(label));
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = std::move(on_click);
    option.transform = [this, spec = std::move(spec)](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return RenderModalFlatButton(theme, spec, state.focused || state.active);
    };
    return ftxui::Button(option);
}

ftxui::Component SearchFilesModalContent::MakeTabButton(
    std::string label,
    int tab_index) {
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = "  " + label + "  ";
    option.on_click = [this, tab_index] { SelectTab(tab_index); };
    option.transform = [this, tab_index, label = std::move(label)](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        const bool selected = selected_tab_ == tab_index;
        auto tab = RenderModalTabButton(theme, label, selected, state.focused);
        return state.focused ? tab | ftxui::underlined : tab;
    };

    return ftxui::Button(option);
}
