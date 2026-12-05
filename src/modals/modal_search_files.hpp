#pragma once

#include "editor/clipboard_controller.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <chrono>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"

#include "modal_interface.hpp"
#include "modal_window.hpp"
#include "json_utils.hpp"
#include "search_in_files.hpp"
#include "theme.hpp"

namespace textlt {

class SearchFilesModalContent : public IModalContent {
public:
    using RootProvider = std::function<std::vector<FileSearchRoot>()>;
    using OpenMatchCallback = std::function<bool(const FileSearchMatch& match, std::string& error)>;
    using ReadClipboardCallback = ClipboardController::ReadCallback;
    using WriteClipboardCallback = ClipboardController::WriteCallback;
    using CloseCallback = std::function<void()>;

    SearchFilesModalContent(
        const Theme* theme,
        RootProvider root_provider,
        OpenMatchCallback on_open,
        ReadClipboardCallback read_clipboard,
        WriteClipboardCallback write_clipboard,
        CloseCallback on_close);

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return container_; }
    std::string GetTitle() override { return "Search in Files"; }
    ftxui::Element RenderTitle() override;
    ModalSizePreference GetModalSizePreference() const override;
    ModalFrameStyle GetModalFrameStyle() const override {
        return ModalFrameStyle::TitleInBorder;
    }
    void Open();
    void SetTheme(const Theme* theme) { theme_ = theme; }

private:
    enum Tab { Options, Search };
    enum OptionsPanel { Scope, Masks };
    enum SearchPanel { Results, History };

    struct DirectoryChoice {
        FileSearchRoot root;
        bool selected = false;
    };

    struct SearchEntry {
        std::string query;
        FileSearchTarget target;
    };

    ftxui::Component MakeTextButton(
        std::string label,
        std::function<void()> on_click);

    ftxui::Component MakeTabButton(
        std::string label,
        int tab_index);
    void SelectTab(int tab_index);
    void ShowMaskEditor();
    void ShowScopeOptions();
    bool HandleFocusEvent(ftxui::Event event);

    void BuildDirectoryChoices();
    void AddDirectoryChoice(
        const FileSearchRoot& root,
        bool selected,
        std::vector<std::string>* seen_paths);

    void RefreshDirectoryLabels();
    void ToggleSelectedDirectory();
    void SelectAllDirectories();
    void ClearDirectorySelection();
    bool HandleDirectoryMouseEvent(ftxui::Event event);

    std::vector<FileSearchRoot> SelectedRoots() const;

    void UseMaskSet(size_t index);
    void ExecuteSearch();
    void ToggleHistory();
    void RememberSearch(const SearchEntry& entry);
    void RecallSearch();
    bool HandleHistoryMouseEvent(ftxui::Event event);
    void OpenSelectedMatch();
    void PasteSearchQuery();
    void ClearSearchQuery();
    void CopyResultText();
    void CopyResultPaths();

    std::filesystem::path CurrentRootPath() const;
    void RestoreSelectedDirectoriesForCurrentRoot();
    void SaveSelectedDirectoriesForCurrentRoot();
    void SelectMaskByValue(const std::string& value);

    void MoveResultSelection(int delta);
    void ClampResultSelection();

    void RebuildResultLabels();
    bool HandleResultsMouseEvent(ftxui::Event event);
    ftxui::Element RenderSelectedResultPreview() const;

    ftxui::Element RenderHeaderRow();
    ftxui::Element RenderOptionsTab();
    ftxui::Element RenderSearchTab();
    ftxui::Element RenderHistory();
    ftxui::Element RenderActions(const ftxui::Component& actions) const;

    ftxui::Element RenderDirectoryList();
    ftxui::Element RenderResultList();
    ftxui::Element RenderContextLine(const FileSearchContextLine& line) const;

    std::string StatusText() const;
    std::string DirectorySummaryText() const;
    std::string MaskName() const;
    std::string FormatLocation(const FileSearchMatch& match) const;
    std::string FormatLineNumber(size_t line_number) const;
    std::string TrimForDisplay(const std::string& text, size_t max_size) const;

    const Theme* theme_ = nullptr;
    RootProvider root_provider_;
    OpenMatchCallback on_open_;
    ReadClipboardCallback read_clipboard_;
    WriteClipboardCallback write_clipboard_;
    CloseCallback on_close_;

    FileSearchEngine engine_;
    FileSearchSummary summary_;

    int selected_tab_ = Search;
    int options_panel_ = Scope;
    int search_panel_ = Results;

    std::vector<FileSearchMaskSet> mask_sets_;
    size_t selected_mask_set_ = 0;

    std::filesystem::path current_root_path_;
    std::vector<DirectoryChoice> directories_;
    std::vector<std::string> directory_labels_;
    int selected_directory_ = 0;

    int query_cursor_position_ = 0;
    std::string query_;
    FileSearchTarget search_target_ = FileSearchTarget::Content;
    std::optional<SearchEntry> completed_search_;
    std::vector<SearchEntry> history_;
    std::vector<std::string> history_labels_;
    int selected_history_ = 0;
    ftxui::Box history_list_box_;
    std::vector<ftxui::Box> history_row_boxes_;
    std::string masks_;
    size_t context_before_ = 0;
    size_t context_after_ = 0;

    std::string status_;

    int selected_result_ = 0;
    std::vector<std::string> result_labels_;
    ftxui::Component result_menu_;
    ftxui::Component result_list_component_;
    ftxui::Box result_list_box_;
    std::vector<ftxui::Box> result_row_boxes_;
    
    std::chrono::steady_clock::time_point last_result_click_time_{};
    int last_clicked_result_ = -1;

    std::chrono::steady_clock::time_point last_directory_click_time_{};
    int last_clicked_directory_ = -1;
    ftxui::Box directory_list_box_;
    std::vector<ftxui::Box> directory_row_boxes_;

    ftxui::Component options_tab_button_;
    ftxui::Component search_tab_button_;

    ftxui::Component query_input_;
    ftxui::Component search_target_button_;
    ftxui::Component run_search_button_;
    ftxui::Component history_button_;
    ftxui::Component history_menu_;
    ftxui::Component history_list_component_;
    ftxui::Component search_paste_button_;
    ftxui::Component search_clear_button_;
    ftxui::Component mask_picker_button_;
    ftxui::Component back_to_scope_button_;
    ftxui::Component mask_actions_;
    ftxui::Component result_actions_;
    std::vector<std::string> filter_labels_;
    int selected_filter_ = 0;
    ftxui::Box filter_list_box_;
    std::vector<ftxui::Box> filter_row_boxes_;
    std::chrono::steady_clock::time_point last_filter_click_time_{};
    int last_clicked_filter_ = -1;

    std::string filter_name_input_;
    std::string filter_value_input_;

    ftxui::Component filter_menu_;
    ftxui::Component filter_list_component_;
    ftxui::Component filter_name_input_component_;
    ftxui::Component filter_value_input_component_;

    ftxui::Component context_before_input_component_;
    ftxui::Component context_after_input_component_;

    ftxui::Component directory_menu_;
    ftxui::Component directory_list_component_;
    ftxui::Component toggle_directory_button_;
    ftxui::Component all_directories_button_;
    ftxui::Component none_directories_button_;

    ftxui::Component container_;

    std::filesystem::path FilterConfigPath() const;

    Json LoadFilterConfig() const;
    bool SaveFilterConfig(const Json& root) const;
    void LoadFilters();
    void SaveFilters();

    void RebuildFilterLabels();
    void SyncFilterInputsFromSelection();
    void UpdateSelectedFilterFromInputs();

    void ApplySelectedFilter();
    bool HandleFilterMouseEvent(ftxui::Event event);
    void AddFilter();
    void DeleteFilter();

    ftxui::Element RenderMaskEditor();
};

class SearchFilesModal {
public:
    using RootProvider = SearchFilesModalContent::RootProvider;
    using OpenMatchCallback = SearchFilesModalContent::OpenMatchCallback;

    SearchFilesModal(
        const Theme* theme,
        RootProvider root_provider,
        OpenMatchCallback on_open,
        SearchFilesModalContent::ReadClipboardCallback read_clipboard,
        SearchFilesModalContent::WriteClipboardCallback write_clipboard);

    ftxui::Component View() const;

    void Open();
    void Close();
    bool IsOpen() const;

private:
    bool open_ = false;
    const Theme* theme_ = nullptr;

    std::shared_ptr<SearchFilesModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
};

} // namespace textlt
