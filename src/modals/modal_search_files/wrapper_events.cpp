SearchFilesModal::SearchFilesModal(
    const Theme* theme,
    RootProvider root_provider,
    OpenMatchCallback on_open,
    SearchFilesModalContent::ReadClipboardCallback read_clipboard,
    SearchFilesModalContent::WriteClipboardCallback write_clipboard)
    : theme_(theme) {
        content_ = std::make_shared<SearchFilesModalContent>(
            theme_,
            std::move(root_provider),
            std::move(on_open),
            std::move(read_clipboard),
            std::move(write_clipboard),
            [this] { Close(); });

    modal_ = std::make_shared<ModalWindow>(content_, theme_, [this] { Close(); });

    modal_->SetBodyFrameScrolling(false);
    modal_->SetFooterVisible(false);
    modal_->SetMaximizeEnabled(true);
}

ftxui::Component SearchFilesModal::View() const {
    return modal_;
}

void SearchFilesModal::Open() {
    open_ = true;
    if (content_) {
        content_->SetTheme(theme_);
        content_->Open();
        content_->GetMainComponent()->TakeFocus();
    }
    if (modal_) {
        modal_->SetTheme(theme_);
    }
}

void SearchFilesModal::Close() {
    open_ = false;
}

bool SearchFilesModal::IsOpen() const {
    return open_;
}

namespace {

int ClickedRow(ftxui::Event& event, const ftxui::Box& list,
               const std::vector<ftxui::Box>& rows) {
    if (!event.is_mouse()) {
        return -1;
    }

    const auto& mouse = event.mouse();
    if (mouse.button != ftxui::Mouse::Left || mouse.motion != ftxui::Mouse::Pressed ||
        !list.Contain(mouse.x, mouse.y)) {
        return -1;
    }

    const auto row = std::find_if(rows.begin(), rows.end(), [&mouse](const ftxui::Box& box) {
        return box.Contain(mouse.x, mouse.y);
    });
    return row == rows.end() ? -1 : static_cast<int>(row - rows.begin());
}

bool RecordDoubleClick(int clicked, int& last_clicked,
                       std::chrono::steady_clock::time_point& last_click_time) {
    const auto now = std::chrono::steady_clock::now();
    const bool double_click = clicked == last_clicked &&
        now - last_click_time <= std::chrono::milliseconds(500);
    last_clicked = double_click ? -1 : clicked;
    last_click_time = now;
    return double_click;
}

} // namespace

bool SearchFilesModalContent::HandleFilterMouseEvent(ftxui::Event event) {
    const int clicked = ClickedRow(event, filter_list_box_, filter_row_boxes_);
    if (clicked < 0 || clicked >= static_cast<int>(filter_labels_.size())) {
        return false;
    }

    filter_menu_->TakeFocus();
    if (selected_filter_ != clicked) {
        selected_filter_ = clicked;
        SyncFilterInputsFromSelection();
    }
    if (RecordDoubleClick(clicked, last_clicked_filter_, last_filter_click_time_)) {
        ApplySelectedFilter();
    }
    return true;
}

bool SearchFilesModalContent::HandleResultsMouseEvent(ftxui::Event event) {
    const int clicked = ClickedRow(event, result_list_box_, result_row_boxes_);
    if (clicked < 0 || clicked >= static_cast<int>(result_labels_.size())) {
        return false;
    }

    result_menu_->TakeFocus();
    selected_result_ = clicked;
    if (RecordDoubleClick(clicked, last_clicked_result_, last_result_click_time_)) {
        OpenSelectedMatch();
    }
    return true;
}

bool SearchFilesModalContent::HandleDirectoryMouseEvent(ftxui::Event event) {
    const int clicked = ClickedRow(event, directory_list_box_, directory_row_boxes_);
    if (clicked < 0 || clicked >= static_cast<int>(directory_labels_.size())) {
        return false;
    }
    directory_menu_->TakeFocus();
    selected_directory_ = clicked;
    if (RecordDoubleClick(clicked, last_clicked_directory_, last_directory_click_time_)) {
        ToggleSelectedDirectory();
    }
    return true;
}

bool SearchFilesModalContent::HandleHistoryMouseEvent(ftxui::Event event) {
    const int clicked = ClickedRow(event, history_list_box_, history_row_boxes_);
    if (clicked < 0 || clicked >= static_cast<int>(history_.size())) {
        return false;
    }
    selected_history_ = clicked;
    RecallSearch();
    return true;
}
