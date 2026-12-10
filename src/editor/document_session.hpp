#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "history_manager.hpp"
#include "text_transformer.hpp"
#include "editor/editor_cursor_state.hpp"
#include "editor/text_buffer.hpp"
#include "editor/text_processor_target.hpp"
#include "editor_utils.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {

enum class DocumentType {
    PlainText,
    Bash,
    CMake,
    Cpp,
    Json,
    Markdown,
    Html,
    Css,
    Go,
    Js,
    Jsx,
    Ts,
    Tsx,
    Php,
    Blade,
    Rust,
    Java,
    Python,
    Xml
};

enum class LineEnding {
    LF,
    CRLF,
};

enum class DiffLineKind { None, Added, Deleted, Changed };

class DocumentSession {
public:
    DocumentSession();
    explicit DocumentSession(std::filesystem::path p);
    DocumentSession(const DocumentSession& other);
    DocumentSession& operator=(const DocumentSession& other);
    DocumentSession(DocumentSession&& other) noexcept;
    DocumentSession& operator=(DocumentSession&& other) noexcept;

    TextBuffer buffer;
    HistoryManager history;

    std::vector<std::string>& lines;
    bool& is_dirty;

    std::filesystem::path path = "Untitled";
    DocumentType type = DocumentType::PlainText;
    LineEnding line_ending = LineEnding::LF;
    bool read_only = false;
    bool temporary = false;
    std::shared_ptr<SpreadsheetSession> spreadsheet;
    // Set only on the temporary documents created by Git side-by-side compare.
    std::string lexer_path;
    std::string git_compare_label;
    std::vector<DiffLineKind> diff_line_kinds;
    bool git_compare = false;
    bool git_compare_has_navigation = false;
    size_t git_compare_navigation_index = 0;
    size_t git_compare_navigation_line = 0;
    size_t git_compare_navigation_total = 0;

    void SetActiveCursorState(EditorCursorState* cursor_state);
    void ClearActiveCursorState();
    EditorCursorState* ActiveCursorStatePointer() const;
    EditorCursorState& CursorState();
    const EditorCursorState& CursorState() const;
    size_t& CursorRow();
    size_t CursorRow() const;
    size_t& CursorCol();
    size_t CursorCol() const;
    Selection& SelectionState();
    const Selection& SelectionState() const;

    void SetPath(std::filesystem::path p);
    void Reset();
    void LoadContent(const std::string& content, std::filesystem::path p);
    std::string ToContent() const;
    std::string LineEndingLabel() const;
    std::string CurrentFilePath() const;
    size_t LineCount() const;
    std::string CurrentLineText() const;
    std::string TextFromCursor() const;
    void EnsureValidBuffer();
    void ClampCursor();
    void SetCursorPosition(size_t row, size_t column);
    void JumpToLine(size_t line_number);
    void MoveCursorHome();
    void MoveCursorEnd();
    void MoveCursorDocumentStart();
    void MoveCursorDocumentEnd();
    void MoveCursorLeft();
    void MoveCursorRight();
    void MoveCursorUp();
    void MoveCursorDown();
    void MoveCursorToPreviousParagraph();
    void MoveCursorToNextParagraph();
    void MoveCursorToPreviousParagraphSelectionBoundary();
    void MoveCursorToNextParagraphSelectionBoundary();
    void MoveCursorToPreviousWord();
    void MoveCursorToNextWord();
    bool HasSelection() const;
    bool SelectionAnchorModeActive() const;
    void BeginSelection();
    void ClearSelection();
    void SetSelectionAnchor(size_t row, size_t column);
    void SetSelectionActive(bool active);
    void SelectAll();
    void SelectCurrentLine();
    void ToggleSelectionAnchor();
    std::string GetSelectedText() const;
    bool IsPositionSelected(size_t x, size_t y) const;
    bool DeleteSelection();
    bool DeleteSelectionWithoutSnapshot();
    HistoryManager::State CurrentState() const;
    void ApplyState(const HistoryManager::State& state);
    void SaveSnapshot();
    void SaveSnapshotForTyping(const std::string& input, bool has_selection);
    void EndTypingGroup();
    bool Undo();
    bool Redo();
    bool InsertText(const std::string& text);
    bool InsertCharacter(const std::string& input);
    bool InsertPairedCharacter(char opening, char closing);
    bool Backspace();
    bool DeleteForward();
    bool DeleteWordBackward();
    bool DeleteWordForward();
    bool DeleteCurrentLine();
    bool ConvertTabsToSpaces(size_t tab_size);
    bool Convert4To2Spaces();
    bool Convert2To4Spaces();
    bool IndentLines(size_t tab_size);
    bool OutdentLines(size_t tab_size);
    bool CanOutdentLines() const;
    bool ChangeCase(transform::CaseMode mode);
    bool MoveLineUp();
    bool MoveLineDown();
    bool DuplicateLine();
    bool MoveLinesUp();
    bool MoveLinesDown();
    bool DuplicateLines();

    void RefreshLexer();
    bool IsMemoryOnly() const;
    std::string DisplayTitle() const;
    std::string TypeLabel() const;
    std::string Label() const;
    std::string LexerId() const;
    std::string CommentPrefix() const;
    std::string LineEndingText() const;

    bool GetTextProcessorTargetText(
        bool whole_document,
        std::string& text,
        std::string& error) const;
    bool ReplaceTextProcessorTargetText(
        bool whole_document,
        const std::string& text,
        std::string& error);
    bool GetCurrentParagraphText(std::string& text, std::string& error) const;
    bool ReplaceCurrentParagraphText(const std::string& text, std::string& error);

    bool GetFormattingRangeText(ProcessorTarget target, std::string& text, std::string& error) const;
    bool ReplaceFormattingRangeText(ProcessorTarget target, const std::string& text, std::string& error);

    static DocumentType DetermineDocumentType(const std::filesystem::path& path);

private:
    void BindFrom(const DocumentSession& other);
    EditorCursorState fallback_cursor_state_;
    EditorCursorState* active_cursor_state_ = &fallback_cursor_state_;
    HistoryManager::State CurrentTextProcessorState() const;
    void ClampTextProcessorCursor();
    void SelectWholeTextProcessorBuffer();
    void ClearTextProcessorSelection();
    std::string SelectedTextFromBuffer() const;
    std::string TextInRange(utils::Position start, utils::Position end) const;
    bool ResolveFormattingRange(ProcessorTarget target, utils::Position& start,
        utils::Position& end, std::string& error) const;
    bool DeleteTextProcessorSelection();
    bool InsertTextProcessorText(const std::string& text);
};

using EditorSession = DocumentSession;

} // namespace textlt
