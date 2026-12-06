#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "editor/document_session.hpp"
#include "editor/document_workspace.hpp"
#include "file_manager.hpp"

namespace textlt {


class DocumentFileController {
public:
    static constexpr size_t kMaxRecentFiles = 60;
    enum class NewDocumentKind { Text, Spreadsheet };

    struct RecentFileEntry {
        std::filesystem::path full_path;
        std::filesystem::path folder_path;
        std::string file_name;
    };

    struct FavoriteFileEntry {
        std::filesystem::path path;
        size_t row = 0;
        size_t column = 0;
    };

    struct SaveAllResult {
        size_t saved_count = 0;
        size_t skipped_count = 0;
        std::string first_error;
    };

    enum class FavoriteToggleStatus {
        Added,
        Removed,
        AlreadyFavorite,
        NeedsSave,
    };

    struct FavoriteToggleResult {
        FavoriteToggleStatus status = FavoriteToggleStatus::NeedsSave;
        std::string path;
    };

    DocumentFileController(FileManager& file_manager, DocumentWorkspace& workspace);

    std::shared_ptr<DocumentSession> ActiveSessionPtr() const;
    DocumentSession* ActiveSession();
    const DocumentSession* ActiveSession() const;

    size_t AddSession(std::shared_ptr<DocumentSession> document);
    size_t NewSession(NewDocumentKind kind);
    void EnsureOneSession(size_t visible_pane_count);
    bool RemoveSession(size_t index, size_t visible_pane_count);
    bool ActivateSession(size_t index, size_t visible_pane_count);

    bool OpenSession(const std::filesystem::path& path, std::string& error,
        FileOpenMode mode = FileOpenMode::Text);
    bool OpenOrCreateSession(const std::filesystem::path& path, std::string& error);
    bool SaveActiveSession(std::string& error);
    bool SaveSessionAs(const std::shared_ptr<DocumentSession>& document,
        const std::filesystem::path& path, std::string& error);
    bool ExportSheetCsv(const std::shared_ptr<DocumentSession>& document, size_t index,
        const std::filesystem::path& path, std::string& error);
    SaveAllResult SaveAllDirtySessions();

    std::string UnsavedDocumentUnder(const std::filesystem::path& directory) const;
    // Refreshes clean file-backed sessions in place. Returns the first read error, if any.
    std::string RefreshSessionsFromDisk(const std::filesystem::path& directory);

    void CloseAllSessions(size_t visible_pane_count);

    void PersistOpenedSessions();
    bool RestoreOpenedSessions(size_t visible_pane_count);

    const std::vector<RecentFileEntry>& RecentFiles() const;
    void RefreshRecentFiles();
    bool RemoveRecentFile(const std::filesystem::path& path);

    const std::vector<FavoriteFileEntry>& FavoriteFiles() const;
    std::vector<std::filesystem::path> FavoriteFilePaths() const;
    bool AddFavorite(const std::filesystem::path& path);
    bool IsFavorite(const std::filesystem::path& path) const;
    bool RemoveFavorite(const std::filesystem::path& path);
    bool MoveFavorite(const std::filesystem::path& path, int direction);
    std::string ActiveSessionFavoritePath() const;
    bool IsActiveSessionFavorite() const;
    void PersistActiveFavoriteCursor();
    void RestoreFavoriteCursor(const std::filesystem::path& path);
    FavoriteToggleResult ToggleActiveFavorite();
    FavoriteToggleResult AddActiveFavorite();

    bool LoadState();
    bool SaveState() const;
    std::filesystem::path StatePath() const;

private:
    struct OpenedFileState {
        std::filesystem::path path;
        std::string content;
        size_t row = 0;
        size_t column = 0;
        bool memory_only = false;
        bool spreadsheet = false;
    };

    struct OpenedConfig {
        std::vector<OpenedFileState> files;
        size_t active_index = 0;
    };

    void AddRestoredSession(const OpenedFileState& entry);
    void AddRecentFile(const std::filesystem::path& path);
    const FavoriteFileEntry* FindFavorite(const std::filesystem::path& path) const;
    bool UpdateFavoriteCursor(const std::filesystem::path& path, size_t row, size_t column);
    OpenedConfig CurrentOpenedConfig() const;
    void SetOpenedConfig(OpenedConfig config);
    bool LoadUnifiedState();
    void LoadRecentFilesFromJson(const std::filesystem::path& path);
    void LoadOpenedFilesFromJson(const std::filesystem::path& path);
    bool RemoveMissingRecentFiles();

    static std::filesystem::path DefaultStatePath();
    static std::filesystem::path UserConfigDirectory();
    static std::filesystem::path NormalizePath(const std::filesystem::path& path);
    static std::filesystem::path NormalizeDocumentPath(const std::filesystem::path& path);
    static RecentFileEntry MakeRecentEntry(const std::filesystem::path& path);

    FileManager& file_manager_;
    DocumentWorkspace& workspace_;
    std::filesystem::path state_path_;
    std::vector<RecentFileEntry> recent_files_;
    std::vector<FavoriteFileEntry> favorite_files_;
    OpenedConfig opened_config_;
};

} // namespace textlt
