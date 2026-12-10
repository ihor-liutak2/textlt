#include "editor/document_file_controller.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "editor/document_session.hpp"
#include "json_utils.hpp"
#include "path_utils.hpp"
#include "sheet/pivot_calculation.hpp"
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "sheet/formulon_workbook.hpp"
#endif
#include "windows_environment_path.hpp"

namespace textlt {
namespace {

std::string Lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::string PathComparisonKey(const std::filesystem::path& path) {
#ifdef _WIN32
    return Lowercase(Utf8FromPath(path));
#else
    return Utf8FromPath(path);
#endif
}

bool PathsEqual(const std::filesystem::path& left, const std::filesystem::path& right) {
    return PathComparisonKey(left) == PathComparisonKey(right);
}

bool IsUnderDirectory(const std::filesystem::path& path, const std::filesystem::path& directory) {
    if (path.empty() || directory.empty()) return false;
    auto component = path.begin();
    for (const auto& parent_component : directory) {
        if (component == path.end() || !PathsEqual(*component, parent_component)) return false;
        ++component;
    }
    return component != path.end();
}

Json AxisDraftToJson(const SheetAxisSizes& axis) {
    Json result = Json::array();
    for (const auto& [index, size] : axis.Overrides()) {
        result.push_back({{"index", index}, {"size", size}});
    }
    return result;
}

void ReadAxisDraft(const Json& item, const char* key, SheetAxisSizes& axis, size_t limit) {
    const auto dimensions = item.find(key);
    if (dimensions == item.end() || !dimensions->is_array()) return;
    for (const auto& dimension : *dimensions) {
        if (!dimension.is_object()) continue;
        const auto index = JsonSize(dimension, "index", limit);
        const auto size = dimension.find("size");
        if (index < limit && size != dimension.end() && size->is_number()) {
            axis.SetFileSize(index, size->get<double>());
        }
    }
}

Json RangesDraftToJson(const std::vector<CellRange>& ranges) {
    Json result = Json::array();
    for (const auto& range : ranges) {
        result.push_back({{"first_row", range.First().row}, {"first_column", range.First().column},
            {"last_row", range.Last().row}, {"last_column", range.Last().column}});
    }
    return result;
}

template <typename LoadRange>
void ReadRangesDraft(const Json& item, const char* key, LoadRange load) {
    const auto ranges = item.find(key);
    if (ranges == item.end() || !ranges->is_array()) return;
    for (const auto& range : *ranges) {
        if (!range.is_object()) continue;
        load(CellRange(
            {JsonSize(range, "first_row", Sheet::kMaxRows), JsonSize(range, "first_column", Sheet::kMaxColumns)},
            {JsonSize(range, "last_row", Sheet::kMaxRows), JsonSize(range, "last_column", Sheet::kMaxColumns)}));
    }
}

Json WorkbookDraftToJson(SpreadsheetSession& workbook) {
    if (SpreadsheetSession::NativeAvailable()) {
        Json cursors = Json::array();
        for (size_t index = 0; index < workbook.SheetCount(); ++index) {
            const auto cursor = workbook.At(index).cursor;
            cursors.push_back({cursor.row, cursor.column});
        }
        return {{"xlsx", workbook.SaveXlsx()}, {"cursors", std::move(cursors)}};
    }
    Json sheets = Json::array();
    for (size_t index = 0; index < workbook.SheetCount(); ++index) {
        const auto& sheet = workbook.At(index);
        Json cells = Json::array();
        for (const auto& [address, cell] : sheet.Cells()) {
            Json value = {{"row", address.row}, {"column", address.column}, {"text", cell.text}};
            if (cell.kind != Cell::Kind::Text) value["kind"] = static_cast<int>(cell.kind);
            if (!cell.format.IsGeneral()) value["format"] = {{"builtin", cell.format.builtin}, {"code", cell.format.code}};
            if (cell.layout.wrap) value["wrap"] = true;
            if (std::any_of(cell.layout.hidden_borders.begin(), cell.layout.hidden_borders.end(), [](bool hidden) {
                return hidden;
            })) {
                value["hidden_borders"] = cell.layout.hidden_borders;
            }
            cells.push_back(std::move(value));
        }
        Json item = {{"name", sheet.name}, {"row", sheet.cursor.row}, {"column", sheet.cursor.column},
            {"cells", std::move(cells)}, {"dirty", sheet.dirty}};
        if (!sheet.row_heights.Overrides().empty()) item["row_heights"] = AxisDraftToJson(sheet.row_heights);
        if (!sheet.column_widths.Overrides().empty()) item["column_widths"] = AxisDraftToJson(sheet.column_widths);
        if (!sheet.LockedRanges().empty()) item["locked_ranges"] = RangesDraftToJson(sheet.LockedRanges());
        if (!sheet.MergedRanges().empty()) item["merged_ranges"] = RangesDraftToJson(sheet.MergedRanges());
        sheets.push_back(std::move(item));
    }
    return sheets;
}

std::optional<SpreadsheetSession> WorkbookDraftFromJson(const Json& value) {
    if (value.is_object()) {
        const auto bytes = value.find("xlsx");
        if (bytes != value.end()) {
            try {
                auto workbook = SpreadsheetSession::LoadXlsx(bytes->get<std::vector<uint8_t>>());
                const auto cursors = value.find("cursors");
                if (cursors != value.end() && cursors->is_array()) {
                    for (size_t i = 0; i < std::min(cursors->size(), workbook.SheetCount()); ++i) {
                        const auto& cell = cursors->at(i);
                        workbook.At(i).cursor = {std::min(cell.at(0).get<size_t>(), Sheet::kMaxRows - 1),
                            std::min(cell.at(1).get<size_t>(), Sheet::kMaxColumns - 1)};
                    }
                }
                return workbook;
            } catch (const std::exception&) {
                return std::nullopt;
            }
        }
    }
    const auto saved_sheets = value.find("sheets");
    const auto& sheet_values = saved_sheets == value.end() ? value : *saved_sheets;
    if (!sheet_values.is_array()) return std::nullopt;
    std::vector<Sheet> sheets;
    for (const auto& item : sheet_values) {
        if (!item.is_object()) continue;
        Sheet sheet;
        sheet.name = JsonString(item, "name", sheet.name);
        sheet.cursor = {std::min(JsonSize(item, "row", 0), Sheet::kMaxRows - 1),
            std::min(JsonSize(item, "column", 0), Sheet::kMaxColumns - 1)};
        ReadAxisDraft(item, "row_heights", sheet.row_heights, Sheet::kMaxRows);
        ReadAxisDraft(item, "column_widths", sheet.column_widths, Sheet::kMaxColumns);
        const auto cells = item.find("cells");
        if (cells != item.end() && cells->is_array()) {
            for (const auto& cell : *cells) {
                if (!cell.is_object()) continue;
                const auto row = JsonSize(cell, "row", Sheet::kMaxRows);
                const auto column = JsonSize(cell, "column", Sheet::kMaxColumns);
                if (row < Sheet::kMaxRows && column < Sheet::kMaxColumns) {
                    const int kind = JsonInt(cell, "kind", 0);
                    Cell value{JsonString(cell, "text"), kind >= 0 && kind <= static_cast<int>(Cell::Kind::Date)
                        ? static_cast<Cell::Kind>(kind) : Cell::Kind::Text};
                    const auto format = cell.find("format");
                    if (format != cell.end() && format->is_object()) {
                        value.format.builtin = static_cast<unsigned>(std::min<size_t>(
                            JsonSize(*format, "builtin", 0), std::numeric_limits<unsigned>::max()));
                        value.format.code = JsonString(*format, "code");
                    }
                    value.layout.wrap = JsonBool(cell, "wrap", false);
                    const auto borders = cell.find("hidden_borders");
                    if (borders != cell.end() && borders->is_array() &&
                        borders->size() == value.layout.hidden_borders.size()) {
                        for (size_t side = 0; side < borders->size(); ++side) {
                            const auto& hidden = (*borders)[side];
                            value.layout.hidden_borders[side] = hidden.is_boolean() && hidden.get<bool>();
                        }
                    }
                    sheet.LoadCell({row, column}, std::move(value));
                }
            }
        }
        ReadRangesDraft(item, "merged_ranges", [&](const CellRange& range) { sheet.LoadMergedRange(range); });
        ReadRangesDraft(item, "locked_ranges", [&](const CellRange& range) { sheet.SetRangeLocked(range, true); });
        sheet.dirty = JsonBool(item, "dirty",
            !sheet.Cells().empty() || !sheet.LockedRanges().empty() || !sheet.MergedRanges().empty());
        sheets.push_back(std::move(sheet));
    }
    if (sheets.empty()) return std::nullopt;
    SpreadsheetSession workbook(std::move(sheets));
    if (!value.is_object()) return workbook;
    workbook.date1904 = JsonBool(value, "date1904", false);
    const auto pivots = value.find("pivots");
    if (pivots == value.end() || pivots->empty()) return workbook;
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
    if (!pivots->is_array()) return std::nullopt;
    try {
        for (const auto& item : *pivots) {
            const auto source = JsonSize(item, "source", workbook.SheetCount());
            const auto output = JsonSize(item, "output", workbook.SheetCount());
            const auto source_range = ParsePivotRange(JsonString(item, "source_range"));
            const auto output_range = ParsePivotRange(JsonString(item, "output_range"));
            const auto name = JsonString(item, "name");
            const auto summary = JsonSize(item, "summary", 0);
            if (!source_range || !output_range || name.empty() || source >= workbook.SheetCount() ||
                output >= workbook.SheetCount() || summary >= PivotSummaryCount()) return std::nullopt;
            const auto width = source_range->Last().column - source_range->First().column + 1;
            const auto index = [&](const char* key) -> std::optional<size_t> {
                if (!item.contains(key)) return std::nullopt;
                const auto field = JsonSize(item, key, width);
                if (field >= width) throw std::runtime_error("Invalid pivot field in the saved draft.");
                return field;
            };
            PivotFields fields{index("rows"), index("columns"), index("values").value_or(0), index("filter"),
                std::nullopt, static_cast<PivotSummary>(summary), JsonBool(item, "row_grand_totals", true),
                JsonBool(item, "column_grand_totals", true)};
            std::optional<Cell> filter;
            if (fields.filter && item.contains("filter_item")) {
                const auto entries = PivotFilterItems(workbook.At(source), *source_range, *fields.filter);
                filter = entries.at(JsonSize(item, "filter_item", entries.size()));
            }
            auto anchor = output_range->First();
            if (fields.filter) anchor.row += 2;
            if (anchor.row >= Sheet::kMaxRows) return std::nullopt;
            workbook.At(output).ReplaceCells(*output_range, {});
            workbook.Synchronize();
            workbook.Native().CreatePivot(source, *source_range, output, anchor, name, fields,
                {{fields.values, fields.summary}}, filter ? &*filter : nullptr);
            workbook.ReadNative();
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return workbook;
#else
    return std::nullopt;
#endif
}

} // namespace

DocumentFileController::DocumentFileController(
    FileManager& file_manager,
    DocumentWorkspace& workspace)
    : file_manager_(file_manager),
      workspace_(workspace),
      state_path_(DefaultStatePath()) {
    LoadState();
}

std::shared_ptr<DocumentSession> DocumentFileController::ActiveSessionPtr() const {
    return workspace_.ActiveSessionPtr();
}

DocumentSession* DocumentFileController::ActiveSession() {
    return workspace_.ActiveSession();
}

const DocumentSession* DocumentFileController::ActiveSession() const {
    return workspace_.ActiveSession();
}

size_t DocumentFileController::AddSession(std::shared_ptr<DocumentSession> document) {
    const size_t session_index = workspace_.AddSession(std::move(document));
    workspace_.AssignSessionToActivePane(session_index);
    return session_index;
}

size_t DocumentFileController::NewSession(NewDocumentKind kind) {
    PersistActiveFavoriteCursor();
    auto document = std::make_shared<DocumentSession>();
    document->Reset();
    if (kind == NewDocumentKind::Spreadsheet) {
        document->spreadsheet = std::make_shared<SpreadsheetSession>();
        document->spreadsheet->Synchronize();
    }
    const size_t session_index = AddSession(std::move(document));
    PersistOpenedSessions();
    return session_index;
}

void DocumentFileController::EnsureOneSession(size_t visible_pane_count) {
    if (!workspace_.Empty()) {
        workspace_.ClampActiveSessionIndex();
        workspace_.AssignSessionToActivePane(workspace_.ActiveSessionIndex());
        workspace_.SyncEditorPaneSessions(visible_pane_count);
        return;
    }

    const size_t session_index = workspace_.AddUntitledSession();
    workspace_.AssignSessionToActivePane(session_index);
    workspace_.SyncEditorPaneSessions(visible_pane_count);
}

bool DocumentFileController::RemoveSession(size_t index, size_t visible_pane_count) {
    if (!workspace_.HasSessionAt(index)) {
        return false;
    }

    workspace_.RemoveSession(index);
    EnsureOneSession(visible_pane_count);
    workspace_.SyncEditorPaneSessions(visible_pane_count);
    PersistOpenedSessions();
    return true;
}

bool DocumentFileController::ActivateSession(size_t index, size_t visible_pane_count) {
    DocumentSession* session = workspace_.SessionAt(index);
    if (!session) {
        return false;
    }

    PersistActiveFavoriteCursor();
    workspace_.AssignSessionToActivePane(index);
    workspace_.SyncEditorPaneSessions(visible_pane_count);
    RestoreFavoriteCursor(session->path);
    PersistOpenedSessions();
    return true;
}

bool DocumentFileController::OpenSession(const std::filesystem::path& path, std::string& error,
    FileOpenMode mode) {
    PersistActiveFavoriteCursor();

    if (mode == FileOpenMode::CsvSheet && !FileManager::IsCsvPath(path)) {
        error = "Choose a .csv file to import as a sheet.";
        return false;
    }

    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        error = "Invalid file path.";
        return false;
    }

    const int open_index = workspace_.FindSessionByPath(normalized_path);
    if (open_index >= 0) {
        const auto index = static_cast<size_t>(open_index);
        const auto* current = workspace_.SessionAt(index);
        const bool spreadsheet = FileManager::IsXlsxPath(normalized_path) || mode == FileOpenMode::CsvSheet;
        if (static_cast<bool>(current->spreadsheet) != spreadsheet) {
            if (current->is_dirty) {
                error = "Save or close the open document before switching between text and sheet.";
                return false;
            }
            auto document = file_manager_.Open(normalized_path, error, mode);
            if (!document) return false;
            workspace_.OpenSessions()[index] = std::move(document);
        }
        workspace_.AssignSessionToActivePane(index);
    } else {
        auto document = file_manager_.Open(normalized_path, error, mode);
        if (!document) return false;
        AddSession(std::move(document));
    }

    RestoreFavoriteCursor(normalized_path);
    AddRecentFile(normalized_path);
    PersistOpenedSessions();
    return true;
}

bool DocumentFileController::OpenOrCreateSession(
    const std::filesystem::path& path,
    std::string& error) {
    if (std::filesystem::exists(path)) {
        return OpenSession(path, error);
    }

    PersistActiveFavoriteCursor();
    auto document = std::make_shared<DocumentSession>();
    document->Reset();
    document->SetPath(path);
    if (FileManager::IsXlsxPath(path)) document->spreadsheet = std::make_shared<SpreadsheetSession>();
    AddSession(document);
    PersistOpenedSessions();
    return true;
}

bool DocumentFileController::SaveActiveSession(std::string& error) {
    const auto document = workspace_.ActiveSessionPtr();
    if (!document) {
        error = "No active document.";
        return false;
    }
    const DocumentSession& session = *document;
    if (session.read_only) {
        error = "Cannot save a read-only Git compare document.";
        return false;
    }
    if (DocumentWorkspace::IsMemoryOnlySession(&session)) {
        error = "Save As required.";
        return false;
    }
    return SaveSessionAs(document, session.path, error);
}

bool DocumentFileController::SaveSessionAs(
    const std::shared_ptr<DocumentSession>& document,
    const std::filesystem::path& path,
    std::string& error) {
    if (!document) {
        error = "No active document.";
        return false;
    }
    const DocumentSession& session = *document;
    if (session.read_only) {
        error = "Cannot save a read-only Git compare document.";
        return false;
    }
    const int index = workspace_.FindSessionByPath(NormalizeDocumentPath(path));
    if (index >= 0 && workspace_.SessionAt(static_cast<size_t>(index)) != document.get()) {
        error = "The destination is already open.";
        return false;
    }
    if (!file_manager_.SaveAs(document, path, error)) {
        return false;
    }
    AddRecentFile(path);
    PersistOpenedSessions();
    return true;
}

DocumentFileController::SaveAllResult DocumentFileController::SaveAllDirtySessions() {
    SaveAllResult result;

    for (const auto& document : workspace_.OpenSessions()) {
        if (!document || !document->is_dirty) {
            continue;
        }

        const DocumentSession& session = *document;
        if (session.read_only) {
            ++result.skipped_count;
            continue;
        }
        if (DocumentWorkspace::IsMemoryOnlySession(&session) ||
            (session.spreadsheet && !FileManager::IsXlsxPath(session.path) && !FileManager::CanSaveCsv(session))) {
            ++result.skipped_count;
            continue;
        }

        std::string error;
        if (file_manager_.SaveAs(document, session.path, error)) {
            AddRecentFile(session.path);
            ++result.saved_count;
        } else if (result.first_error.empty()) {
            result.first_error = error;
        }
    }

    PersistOpenedSessions();
    return result;
}

std::string DocumentFileController::UnsavedDocumentUnder(const std::filesystem::path& directory) const {
    const auto root = NormalizePath(directory);
    for (const auto& document : workspace_.OpenSessions()) {
        if (!document || document->temporary || DocumentWorkspace::IsMemoryOnlySession(document) ||
            !document->is_dirty) continue;
        if (IsUnderDirectory(NormalizeDocumentPath(document->path), root) ||
            IsUnderDirectory(document->path.lexically_normal(), root)) {
            return document->DisplayTitle();
        }
    }
    return {};
}

std::string DocumentFileController::RefreshSessionsFromDisk(const std::filesystem::path& directory) {
    const auto root = NormalizePath(directory);
    std::string first_error;
    for (size_t index = 0; index < workspace_.SessionCount(); ++index) {
        const auto document = workspace_.SessionPtrAt(index);
        if (!document || document->temporary || DocumentWorkspace::IsMemoryOnlySession(document) ||
            document->is_dirty ||
            !IsUnderDirectory(NormalizeDocumentPath(document->path), root)) {
            continue;
        }

        std::shared_ptr<DocumentSession> disk;
        std::string error;
        std::error_code ec;
        const auto state = std::filesystem::status(document->path, ec);
        if (std::filesystem::is_regular_file(state)) {
            disk = file_manager_.Open(document->path, error,
                document->spreadsheet && FileManager::IsCsvPath(document->path)
                    ? FileOpenMode::CsvSheet : FileOpenMode::Automatic);
        } else if (state.type() != std::filesystem::file_type::not_found &&
                   ec != std::errc::not_a_directory) {
            error = "Unable to reload " + document->DisplayTitle() + ".";
        }
        if (!error.empty()) {
            if (first_error.empty()) first_error = std::move(error);
            continue;
        }
        if (document->spreadsheet) {
            SpreadsheetSession refreshed = disk ? std::move(*disk->spreadsheet) : SpreadsheetSession{};
            for (size_t tab = 0; tab < std::min(refreshed.SheetCount(), document->spreadsheet->SheetCount()); ++tab) {
                refreshed.At(tab).cursor = document->spreadsheet->At(tab).cursor;
            }
            document->spreadsheet = std::make_shared<SpreadsheetSession>(std::move(refreshed));
            continue;
        }
        // A removed path stays open as an empty buffer so a later apply/pop
        // can reload it without losing the editor tab or pane assignment.
        if (disk && disk->lines == document->lines && disk->line_ending == document->line_ending) continue;
        if (!disk && document->lines == std::vector<std::string>{""}) continue;
        document->line_ending = disk ? disk->line_ending : LineEnding::LF;
        document->buffer.SetLines(disk ? std::move(disk->lines) : std::vector<std::string>{""});
        document->is_dirty = false;
        document->history.Clear();
        document->ClearSelection();
        auto* active_cursor = document->ActiveCursorStatePointer();
        for (size_t pane = 0; pane < workspace_.EditorPaneCount(); ++pane) {
            if (workspace_.PaneSessionIndex(pane) != index) continue;
            if (auto* viewport = workspace_.PaneViewport(pane)) {
                document->SetActiveCursorState(&viewport->CursorState());
                document->ClearSelection();
            }
        }
        document->SetActiveCursorState(active_cursor);
    }
    return first_error;
}

void DocumentFileController::CloseAllSessions(size_t visible_pane_count) {
    workspace_.ClearSessions();
    EnsureOneSession(visible_pane_count);
    PersistOpenedSessions();
}

void DocumentFileController::PersistOpenedSessions() {
    try {
        opened_config_ = CurrentOpenedConfig();
    } catch (const std::exception&) {
        return;
    }
    SaveState();
}

bool DocumentFileController::RestoreOpenedSessions(size_t visible_pane_count) {
    if (opened_config_.files.empty()) {
        return false;
    }

    workspace_.ClearSessions();
    unrestored_workbook_drafts_.clear();
    for (const OpenedFileState& entry : opened_config_.files) {
        AddRestoredSession(entry);
    }

    if (workspace_.Empty()) {
        return false;
    }

    workspace_.SetActiveSessionIndex(std::min(opened_config_.active_index, workspace_.SessionCount() - 1));
    workspace_.AssignSessionToActivePane(workspace_.ActiveSessionIndex());
    workspace_.SyncEditorPaneSessions(visible_pane_count);
    PersistOpenedSessions();
    return true;
}

const std::vector<DocumentFileController::RecentFileEntry>&
DocumentFileController::RecentFiles() const {
    return recent_files_;
}

void DocumentFileController::RefreshRecentFiles() {
    if (RemoveMissingRecentFiles()) {
        SaveState();
    }
}

bool DocumentFileController::RemoveRecentFile(const std::filesystem::path& path) {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return false;
    }

    const size_t old_size = recent_files_.size();
    recent_files_.erase(
        std::remove_if(
            recent_files_.begin(),
            recent_files_.end(),
            [&normalized_path](const RecentFileEntry& entry) {
                return PathsEqual(entry.full_path, normalized_path);
            }),
        recent_files_.end());
    if (recent_files_.size() == old_size) {
        return false;
    }
    SaveState();
    return true;
}

const std::vector<DocumentFileController::FavoriteFileEntry>&
DocumentFileController::FavoriteFiles() const {
    return favorite_files_;
}

std::vector<std::filesystem::path> DocumentFileController::FavoriteFilePaths() const {
    std::vector<std::filesystem::path> paths;
    paths.reserve(favorite_files_.size());
    for (const FavoriteFileEntry& favorite : favorite_files_) {
        paths.push_back(favorite.path);
    }
    return paths;
}

bool DocumentFileController::RemoveFavorite(const std::filesystem::path& path) {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return false;
    }

    const size_t old_size = favorite_files_.size();
    favorite_files_.erase(
        std::remove_if(
            favorite_files_.begin(),
            favorite_files_.end(),
            [&normalized_path](const FavoriteFileEntry& favorite) {
                return PathsEqual(favorite.path, normalized_path);
            }),
        favorite_files_.end());
    if (favorite_files_.size() == old_size) {
        return false;
    }
    SaveState();
    return true;
}

bool DocumentFileController::MoveFavorite(
    const std::filesystem::path& path, int direction) {
    if (direction != -1 && direction != 1) {
        return false;
    }
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return false;
    }

    const auto favorite = std::find_if(
        favorite_files_.begin(),
        favorite_files_.end(),
        [&normalized_path](const FavoriteFileEntry& entry) {
            return PathsEqual(entry.path, normalized_path);
        });
    if (favorite == favorite_files_.end()) {
        return false;
    }

    const auto index = std::distance(favorite_files_.begin(), favorite);
    const auto target_index = index + direction;
    if (target_index < 0 ||
        target_index >= static_cast<std::ptrdiff_t>(favorite_files_.size())) {
        return false;
    }

    const auto target = favorite_files_.begin() + target_index;
    std::iter_swap(favorite, target);
    if (SaveState()) {
        return true;
    }
    std::iter_swap(favorite, target);
    return false;
}

std::string DocumentFileController::ActiveSessionFavoritePath() const {
    const DocumentSession* session = ActiveSession();
    if (!session) {
        return {};
    }
    const std::filesystem::path normalized_path = NormalizeDocumentPath(session->CurrentFilePath());
    return Utf8FromPath(normalized_path);
}

bool DocumentFileController::IsActiveSessionFavorite() const {
    const std::string path = ActiveSessionFavoritePath();
    return !path.empty() && IsFavorite(path);
}

void DocumentFileController::PersistActiveFavoriteCursor() {
    const DocumentSession* session = ActiveSession();
    if (!session || session->git_compare) {
        return;
    }

    const std::filesystem::path favorite_path = NormalizeDocumentPath(session->CurrentFilePath());
    if (favorite_path.empty() || !IsFavorite(favorite_path)) {
        return;
    }

    UpdateFavoriteCursor(favorite_path, session->CursorRow(), session->CursorCol());
}

void DocumentFileController::RestoreFavoriteCursor(const std::filesystem::path& path) {
    const FavoriteFileEntry* favorite = FindFavorite(path);
    const auto document = workspace_.ActiveSessionPtr();
    if (!favorite || !document) {
        return;
    }
    document->SetCursorPosition(favorite->row, favorite->column);
}

DocumentFileController::FavoriteToggleResult DocumentFileController::AddActiveFavorite() {
    FavoriteToggleResult result;
    result.path = ActiveSessionFavoritePath();
    if (result.path.empty()) {
        result.status = FavoriteToggleStatus::NeedsSave;
        return result;
    }

    if (IsFavorite(result.path)) {
        result.status = FavoriteToggleStatus::AlreadyFavorite;
        return result;
    }

    std::error_code error;
    if (!std::filesystem::is_regular_file(result.path, error)) {
        result.status = FavoriteToggleStatus::NeedsSave;
        return result;
    }

    AddFavorite(result.path);
    PersistActiveFavoriteCursor();
    result.status = FavoriteToggleStatus::Added;
    return result;
}

DocumentFileController::FavoriteToggleResult DocumentFileController::ToggleActiveFavorite() {
    FavoriteToggleResult result;
    result.path = ActiveSessionFavoritePath();
    if (result.path.empty()) {
        result.status = FavoriteToggleStatus::NeedsSave;
        return result;
    }

    if (IsFavorite(result.path)) {
        RemoveFavorite(result.path);
        result.status = FavoriteToggleStatus::Removed;
        return result;
    }

    std::error_code error;
    if (!std::filesystem::is_regular_file(result.path, error)) {
        result.status = FavoriteToggleStatus::NeedsSave;
        return result;
    }

    AddFavorite(result.path);
    PersistActiveFavoriteCursor();
    result.status = FavoriteToggleStatus::Added;
    return result;
}

bool DocumentFileController::LoadState() {
    recent_files_.clear();
    favorite_files_.clear();
    opened_config_ = {};
    unrestored_workbook_drafts_.clear();

    const bool loaded_state = LoadUnifiedState();
    if (RemoveMissingRecentFiles()) {
        SaveState();
    }
    return loaded_state;
}

bool DocumentFileController::SaveState() const {
    Json root = Json::object();

    root["recent_files"] = Json::array();
    for (const RecentFileEntry& entry : recent_files_) {
        root["recent_files"].push_back({{"path", Utf8FromPath(entry.full_path)}});
    }

    root["favorites"] = Json::array();
    for (const FavoriteFileEntry& favorite : favorite_files_) {
        root["favorites"].push_back({
            {"path", Utf8FromPath(favorite.path)},
            {"row", favorite.row},
            {"column", favorite.column},
        });
    }

    root["active_opened_index"] = opened_config_.active_index;
    root["opened_files"] = Json::array();
    for (const OpenedFileState& entry : opened_config_.files) {
        Json file = {
            {"memory_only", entry.memory_only},
            {"path", Utf8FromPath(entry.path)},
            {"row", entry.row},
            {"column", entry.column},
        };
        if (!entry.draft_workbook.empty()) {
            file["workbook"] = Json::parse(entry.draft_workbook);
        } else if (entry.memory_only) {
            file["content"] = entry.content;
        }
        if (entry.spreadsheet) file["spreadsheet"] = true;
        root["opened_files"].push_back(std::move(file));
    }

    return WriteJsonAtomically(state_path_, root);
}

std::filesystem::path DocumentFileController::StatePath() const {
    return state_path_;
}

void DocumentFileController::AddRestoredSession(const OpenedFileState& entry) {
    if (entry.memory_only) {
        auto document = std::make_shared<DocumentSession>();
        document->Reset();
        if (!entry.draft_workbook.empty()) {
            auto restored = WorkbookDraftFromJson(Json::parse(entry.draft_workbook));
            if (!restored) {
                unrestored_workbook_drafts_.push_back(entry);
                return;
            }
            document->spreadsheet = std::make_shared<SpreadsheetSession>(std::move(*restored));
        } else if (entry.spreadsheet) {
            try {
                document->spreadsheet = std::make_shared<SpreadsheetSession>(CsvCodec::Decode(entry.content));
            } catch (const std::runtime_error&) {
                return;
            }
            document->spreadsheet->At(0).cursor = {entry.row, entry.column};
            document->spreadsheet->At(0).dirty = true;
        } else {
            document->LoadContent(entry.content, "Untitled");
            document->SetCursorPosition(entry.row, entry.column);
        }
        if (document->spreadsheet) {
            auto& workbook = *document->spreadsheet;
            workbook.MarkUntrackedEdit();
            for (size_t index = 0; index < workbook.SheetCount(); ++index) {
                const auto& sheet = workbook.At(index);
                if (sheet.dirty) workbook.MarkUntrackedEdit(sheet.Id());
            }
        }
        document->is_dirty = true;
        AddSession(document);
        return;
    }

    std::error_code error_code;
    if (!std::filesystem::is_regular_file(entry.path, error_code)) {
        return;
    }

    std::string error;
    auto document = file_manager_.Open(entry.path, error,
        entry.spreadsheet && FileManager::IsCsvPath(entry.path) ? FileOpenMode::CsvSheet : FileOpenMode::Automatic);
    if (!document) {
        return;
    }
    if (document->spreadsheet) {
        document->spreadsheet->At(0).cursor = {entry.row, entry.column};
    } else {
        document->SetCursorPosition(entry.row, entry.column);
    }
    AddSession(document);
}

void DocumentFileController::AddRecentFile(const std::filesystem::path& path) {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return;
    }

    RecentFileEntry entry = MakeRecentEntry(normalized_path);
    recent_files_.erase(
        std::remove_if(
            recent_files_.begin(),
            recent_files_.end(),
            [&entry](const RecentFileEntry& existing) {
                return PathsEqual(existing.full_path, entry.full_path);
            }),
        recent_files_.end());
    recent_files_.insert(recent_files_.begin(), std::move(entry));

    if (recent_files_.size() > kMaxRecentFiles) {
        recent_files_.resize(kMaxRecentFiles);
    }
    SaveState();
}

bool DocumentFileController::AddFavorite(const std::filesystem::path& path) {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty() || IsFavorite(normalized_path)) {
        return false;
    }

    favorite_files_.push_back({normalized_path, 0, 0});
    SaveState();
    return true;
}

bool DocumentFileController::IsFavorite(const std::filesystem::path& path) const {
    return FindFavorite(path) != nullptr;
}

const DocumentFileController::FavoriteFileEntry* DocumentFileController::FindFavorite(
    const std::filesystem::path& path) const {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return nullptr;
    }

    auto iter = std::find_if(
        favorite_files_.begin(),
        favorite_files_.end(),
        [&normalized_path](const FavoriteFileEntry& favorite) {
            return PathsEqual(favorite.path, normalized_path);
        });
    return iter == favorite_files_.end() ? nullptr : &*iter;
}

bool DocumentFileController::UpdateFavoriteCursor(
    const std::filesystem::path& path,
    size_t row,
    size_t column) {
    const std::filesystem::path normalized_path = NormalizeDocumentPath(path);
    if (normalized_path.empty()) {
        return false;
    }

    auto iter = std::find_if(
        favorite_files_.begin(),
        favorite_files_.end(),
        [&normalized_path](const FavoriteFileEntry& favorite) {
            return PathsEqual(favorite.path, normalized_path);
        });
    if (iter == favorite_files_.end()) {
        return false;
    }

    iter->row = row;
    iter->column = column;
    return SaveState();
}

DocumentFileController::OpenedConfig DocumentFileController::CurrentOpenedConfig() const {
    OpenedConfig opened_config;
    bool active_index_saved = false;

    for (size_t session_index = 0; session_index < workspace_.SessionCount(); ++session_index) {
        const auto& document = workspace_.OpenSessions()[session_index];
        const DocumentSession* session = workspace_.SessionAt(session_index);
        if (!document || !session || session->temporary || session->read_only) {
            continue;
        }

        OpenedFileState entry;
        entry.spreadsheet = static_cast<bool>(session->spreadsheet);
        entry.row = session->spreadsheet ? session->spreadsheet->At(0).cursor.row : session->CursorRow();
        entry.column = session->spreadsheet ? session->spreadsheet->At(0).cursor.column : session->CursorCol();

        if (DocumentWorkspace::IsMemoryOnlySession(session)) {
            if (session->spreadsheet) {
                if (!session->is_dirty) continue;
                entry.draft_workbook = WorkbookDraftToJson(*document->spreadsheet).dump();
            } else {
                entry.content = session->ToContent();
                if (entry.content.empty()) continue;
            }
            entry.memory_only = true;
            entry.path = "Untitled";
        } else {
            const std::filesystem::path normalized_path = NormalizeDocumentPath(session->path);
            if (normalized_path.empty()) {
                continue;
            }
            std::error_code error;
            if (!std::filesystem::is_regular_file(normalized_path, error)) {
                continue;
            }
            entry.memory_only = false;
            entry.path = normalized_path;
        }

        if (session_index == workspace_.ActiveSessionIndex()) {
            opened_config.active_index = opened_config.files.size();
            active_index_saved = true;
        }
        opened_config.files.push_back(std::move(entry));
    }

    if (!active_index_saved || opened_config.active_index >= opened_config.files.size()) {
        opened_config.active_index = opened_config.files.empty() ? 0 : opened_config.files.size() - 1;
    }
    opened_config.files.insert(opened_config.files.end(), unrestored_workbook_drafts_.begin(),
        unrestored_workbook_drafts_.end());
    return opened_config;
}

void DocumentFileController::SetOpenedConfig(OpenedConfig config) {
    if (config.active_index >= config.files.size()) {
        config.active_index = config.files.empty() ? 0 : config.files.size() - 1;
    }
    opened_config_ = std::move(config);
}

bool DocumentFileController::LoadUnifiedState() {
    const Json root = LoadJsonObject(state_path_);
    if (root.empty()) {
        return false;
    }

    LoadRecentFilesFromJson(state_path_);

    favorite_files_.clear();
    const auto favorites_iter = root.find("favorites");
    if (favorites_iter != root.end() && favorites_iter->is_array()) {
        for (const Json& object : *favorites_iter) {
            if (!object.is_object()) {
                continue;
            }
            const std::filesystem::path normalized_path = NormalizeDocumentPath(
                textlt::PathFromUtf8(JsonString(object, "path")));
            if (normalized_path.empty() || IsFavorite(normalized_path)) {
                continue;
            }
            favorite_files_.push_back({
                normalized_path,
                JsonSize(object, "row", 0),
                JsonSize(object, "column", 0),
            });
        }
    }

    LoadOpenedFilesFromJson(state_path_);
    return true;
}

void DocumentFileController::LoadRecentFilesFromJson(const std::filesystem::path& path) {
    const Json root = LoadJsonObject(path);
    const auto files = root.find("recent_files");
    if (files == root.end() || !files->is_array()) {
        return;
    }

    for (const Json& item : *files) {
        std::string path_value;
        if (item.is_string()) {
            path_value = item.get<std::string>();
        } else if (item.is_object()) {
            path_value = JsonString(item, "path");
        }
        const std::filesystem::path normalized_path = NormalizeDocumentPath(
            textlt::PathFromUtf8(path_value));
        if (normalized_path.empty()) {
            continue;
        }
        RecentFileEntry entry = MakeRecentEntry(normalized_path);
        if (std::find_if(
                recent_files_.begin(),
                recent_files_.end(),
                [&entry](const RecentFileEntry& existing) {
                    return PathsEqual(existing.full_path, entry.full_path);
                }) == recent_files_.end()) {
            recent_files_.push_back(std::move(entry));
        }
        if (recent_files_.size() >= kMaxRecentFiles) {
            break;
        }
    }
}

void DocumentFileController::LoadOpenedFilesFromJson(const std::filesystem::path& path) {
    const Json root = LoadJsonObject(path);
    const size_t active_index = JsonSize(root, "active_opened_index", JsonSize(root, "active_index", 0));
    const auto files_iter = root.find("opened_files");
    if (files_iter == root.end() || !files_iter->is_array()) {
        return;
    }

    OpenedConfig config;
    config.active_index = active_index;
    for (const Json& object : *files_iter) {
        if (!object.is_object()) {
            continue;
        }
        OpenedFileState entry;
        entry.memory_only = JsonBool(object, "memory_only", false);
        entry.spreadsheet = JsonBool(object, "spreadsheet", false);
        entry.path = textlt::PathFromUtf8(JsonString(object, "path"));
        entry.content = JsonString(object, "content");
        entry.row = JsonSize(object, "row", 0);
        entry.column = JsonSize(object, "column", 0);

        if (entry.memory_only) {
            const auto workbook = object.find("workbook");
            if (workbook != object.end()) entry.draft_workbook = workbook->dump();
            if (!entry.draft_workbook.empty() || !entry.content.empty()) {
                config.files.push_back(std::move(entry));
            }
            continue;
        }

        const std::filesystem::path normalized_path = NormalizeDocumentPath(entry.path);
        if (normalized_path.empty()) {
            continue;
        }
        entry.path = normalized_path;
        config.files.push_back(std::move(entry));
    }
    SetOpenedConfig(std::move(config));
}

bool DocumentFileController::RemoveMissingRecentFiles() {
    const size_t old_size = recent_files_.size();
    recent_files_.erase(
        std::remove_if(
            recent_files_.begin(),
            recent_files_.end(),
            [](const RecentFileEntry& entry) {
                std::error_code error;
                return !std::filesystem::is_regular_file(entry.full_path, error);
            }),
        recent_files_.end());
    return recent_files_.size() != old_size;
}

std::filesystem::path DocumentFileController::DefaultStatePath() {
    const std::filesystem::path directory = UserConfigDirectory();
    if (directory.empty()) {
        return "document_files.json";
    }
    return directory / "document_files.json";
}

std::filesystem::path DocumentFileController::UserConfigDirectory() {
#ifdef _WIN32
    const std::filesystem::path app_data = WindowsEnvironmentPath(L"APPDATA");
    if (!app_data.empty()) {
        return app_data / "textlt";
    }

    const std::filesystem::path user_profile =
        WindowsEnvironmentPath(L"USERPROFILE");
    if (!user_profile.empty()) {
        return user_profile / "AppData" / "Roaming" / "textlt";
    }
    return {};
#else
    const char* home = std::getenv("HOME");
    if (!home || std::string(home).empty()) {
        return {};
    }
    return std::filesystem::path(home) / ".config" / "textlt";
#endif
}

std::filesystem::path DocumentFileController::NormalizePath(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }

    std::error_code error;
    std::filesystem::path normalized_path = std::filesystem::absolute(path, error);
    if (error) {
        return {};
    }

    normalized_path = std::filesystem::weakly_canonical(normalized_path, error);
    if (error) {
        normalized_path = normalized_path.lexically_normal();
    }
    return normalized_path;
}

std::filesystem::path DocumentFileController::NormalizeDocumentPath(
    const std::filesystem::path& path) {
    if (path.empty() || path == "Untitled" || path == "untitled.txt") {
        return {};
    }
    return NormalizePath(path);
}

DocumentFileController::RecentFileEntry DocumentFileController::MakeRecentEntry(
    const std::filesystem::path& path) {
    RecentFileEntry entry;
    entry.full_path = path;
    entry.folder_path = path.parent_path();
    entry.file_name = Utf8FromPath(path.filename());
    return entry;
}

} // namespace textlt
