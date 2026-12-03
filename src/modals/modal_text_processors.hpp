#pragma once

#include <array>
#include <functional>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/box.hpp"

#include "editor/text_processor_target.hpp"
#include "syntax_highlighter.hpp"
#include "modal_interface.hpp"
#include "modal_window.hpp"
#include "text_parser_manager.hpp"
#include "theme.hpp"

namespace textlt {

using QuickFileKind = SyntaxHighlighter::FileKind;

class TextProcessorsModalContent : public IModalContent {
public:
    using TargetTextProvider = std::function<bool(
        ProcessorTarget target,
        std::string& text,
        std::string& error)>;
    using ReplaceTargetCallback = std::function<bool(
        ProcessorTarget target,
        const std::string& text,
        std::string& error)>;
    using CopyCallback = std::function<bool(const std::string&)>;
    using CloseCallback = std::function<void()>;

    TextProcessorsModalContent(
        const Theme* theme,
        TargetTextProvider target_text_provider,
        ReplaceTargetCallback replace_target_text,
        CloseCallback on_close,
        CopyCallback copy_text);

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return quick_mode_ ? quick_controls_ : container_; }
    std::string GetTitle() override { return quick_mode_ ? "Quick Text Formatting" : "Text Processors"; }
    ftxui::Element RenderTitle() override;
    ModalSizePreference GetModalSizePreference() const override;
    ModalFrameStyle GetModalFrameStyle() const override {
        return ModalFrameStyle::TitleInBorder;
    }
    std::string GetFooterText() const override { return quick_mode_ ? status_ : ""; }
    bool FooterTextAboveButtons() const override { return quick_mode_; }

    void SetTheme(const Theme* theme) { theme_ = theme; }
    void Open(QuickFileKind file_kind = QuickFileKind::Plain);
    void Close();
    void OpenQuick(bool use_paragraph, QuickFileKind file_kind = QuickFileKind::Plain);
    bool BeginQuickAssignment();
    void CancelQuickAssignment();
    bool AssigningQuickSlot() const { return pending_quick_command_.has_value(); }
    void PromptRemoveQuick();
    bool HandleQuickKey(ftxui::Event event);
    void Reload();
    void ApplySelected();
    void TogglePinned();
    bool HandleEvent(ftxui::Event event);

private:
    friend class TextProcessorsModal;

    bool PromptForJsonParameters(const TextParserDefinition* parser, std::function<void()> submit);
    void BuildJsonPopupControls();
    void ApplySelectedWithInputs();
    void SubmitJsonParameters();
    void CloseJsonPopup();
    void ShowJsonReport(const std::string& title);
    ftxui::Element RenderJsonPopup() const;
    bool HandleJsonPopupEvent(ftxui::Event event);

    ftxui::Component MakeTextButton(
        std::string label,
        std::function<void()> on_click);

    void SetScope(TextParserScope scope);
    void SetGroup(std::string group);
    TextParserScope CurrentScope() const;
    void RebuildParserList();
    void RebuildParserListKeepingSelection(const std::string& parser_id);
    void SyncParamsFromSelection();
    const TextParserDefinition* SelectedParser() const;
    bool ValidateCurrentInputs(
        std::unordered_map<std::string, std::string>& params,
        int& repeat_count,
        std::string& error) const;
    bool ReadParameters(const TextParserDefinition& parser,
        std::unordered_map<std::string, std::string>& params, std::string& error) const;
    int RepeatCountOrDefault() const;
    void MoveParserSelection(int row_delta, int column_delta = 0);
    void MoveParserSelectionToIndex(int index);
    void EnsureSelectionVisible();

    ftxui::Element RenderScopeTabs() const;
    ftxui::Element RenderGroupTabs() const;
    ftxui::Element RenderSelectedParserInfo() const;
    ftxui::Element RenderParameterFields() const;
    ftxui::Element RenderProcessorGrid() const;
    ftxui::Element RenderProcessorColumn(bool right_column, int visible_rows) const;
    ftxui::Element RenderProcessorCell(int parser_index, int width, int cell_slot) const;
    ftxui::Element RenderStatusLine() const;
    ftxui::Element RenderReportPreview() const;

    std::vector<std::string> WrapText(const std::string& text, size_t width) const;
    std::string TrimForDisplay(const std::string& text, size_t max_size) const;
    std::string ScopeLabel(TextParserScope scope) const;
    std::string ScopeDisplay(TextParserScope scope) const;
    std::vector<std::string> AvailableGroupsForCurrentScope() const;
    void EnsureActiveGroupIsAvailable();
    std::string NormalizedParamType(const std::string& type) const;
    std::string ParamHintText() const;

    struct QuickCommand {
        std::string id;
        std::string name;
        std::unordered_map<std::string, std::string> params;
        int repeat = 1;
    };
    using QuickSlots = std::array<std::optional<QuickCommand>, 10>;
    void BuildQuickControls();
    bool QuickTabVisible(size_t tab) const;
    void SwitchQuickTab(size_t tab);
    void UpdateQuickHint();
    std::string QuickTargetLabel() const;
    void AssignQuickSlot(int index);
    void ActivateQuickSlot(int index);
    bool LoadQuickSlots();
    bool SaveQuickSlots(const QuickSlots& slots);
    void RefreshQuickLabels();
    void RunQuick(int index);
    void RemoveQuick();
    ftxui::Element RenderQuick();
    void ApplyConfigured(const TextParserDefinition& parser,
        const std::unordered_map<std::string, std::string>& params, int repeat_count, ProcessorTarget target);
    QuickSlots quick_slots_;
    std::optional<QuickCommand> pending_quick_command_;
    QuickFileKind quick_file_kind_ = QuickFileKind::Plain;
    size_t quick_tab_ = 0;
    std::vector<ftxui::Box> quick_tab_boxes_;
    std::array<ftxui::Box, std::tuple_size<QuickSlots>::value> quick_slot_boxes_{};
    bool quick_has_selection_ = false;
    bool quick_slots_loaded_ = false;
    std::vector<std::string> quick_labels_;
    int quick_selected_ = 0;
    bool quick_mode_ = false;
    ProcessorTarget quick_target_ = ProcessorTarget::Selection;
    bool removing_ = false;
    std::string remove_number_;
    ftxui::Component quick_menu_;
    ftxui::Component remove_input_;
    ftxui::Component quick_controls_;
    const Theme* theme_ = nullptr;
    TargetTextProvider target_text_provider_;
    ReplaceTargetCallback replace_target_text_;
    CloseCallback on_close_;
    CopyCallback copy_text_;
    enum JsonPopupLayer { NoJsonPopup, JsonParameters, JsonReport };
    int json_popup_layer_ = NoJsonPopup;
    const TextParserDefinition* json_param_parser_ = nullptr;
    std::function<void()> json_submit_;
    std::vector<ftxui::Component> json_inputs_;
    ftxui::Component json_parameter_controls_;
    ftxui::Component json_report_controls_;
    ftxui::Component json_apply_button_;
    ftxui::Component json_close_button_;
    ftxui::Component json_copy_button_;
    ftxui::Component json_report_close_button_;
    std::string json_report_title_;
    std::vector<std::string> json_report_lines_;
    int json_report_top_ = 0;
    std::string json_copy_status_;

    TextParserManager manager_;
    TextParserScope active_scope_ = TextParserScope::Text;
    std::string active_group_ = "All";
    std::vector<const TextParserDefinition*> filtered_parsers_;
    int selected_parser_ = 0;
    int parser_list_top_row_ = 0;

    bool whole_document_ = false;
    std::string repeat_count_ = "1";
    int repeat_cursor_ = 1;
    std::vector<std::string> param_values_ = {"", "", "", ""};
    std::vector<int> param_cursors_ = {0, 0, 0, 0};
    std::string status_ = "Select a text processor.";
    bool status_is_error_ = false;
    std::string report_text_;

    ftxui::Component text_tab_button_;
    ftxui::Component paragraph_tab_button_;
    ftxui::Component code_tab_button_;
    std::vector<ftxui::Component> group_tab_buttons_;
    ftxui::Component processor_grid_component_;
    std::vector<ftxui::Component> param_inputs_;
    ftxui::Component repeat_input_;
    ftxui::Component whole_document_checkbox_;
    ftxui::Component container_;

    static constexpr int kMaxVisibleProcessorCells = 64;
    mutable std::array<ftxui::Box, kMaxVisibleProcessorCells> processor_cell_boxes_{};
    mutable std::array<int, kMaxVisibleProcessorCells> processor_cell_indices_{};
    mutable int processor_cell_count_ = 0;
};

class TextProcessorsModal {
public:
    using TargetTextProvider = TextProcessorsModalContent::TargetTextProvider;
    using ReplaceTargetCallback = TextProcessorsModalContent::ReplaceTargetCallback;
    using CopyCallback = TextProcessorsModalContent::CopyCallback;

    TextProcessorsModal(
        const Theme* theme,
        TargetTextProvider target_text_provider,
        ReplaceTargetCallback replace_target_text,
        CopyCallback copy_text = {});

    ftxui::Component View() const;

    void Open(QuickFileKind file_kind = QuickFileKind::Plain);
    void OpenQuick(bool use_paragraph, QuickFileKind file_kind = QuickFileKind::Plain);
    void Close();
    bool IsOpen() const;
    bool OnEvent(ftxui::Event event);

private:
    void SetProcessorFooter();
    void StartQuickAssignment();
    bool HandleQuickEvent(ftxui::Event event);
    void RestoreProcessorControls();
    ftxui::Component view_;
    bool open_ = false;
    const Theme* theme_ = nullptr;

    std::shared_ptr<TextProcessorsModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
};

} // namespace textlt
