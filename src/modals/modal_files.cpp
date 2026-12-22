#include "ui_scrollbar.hpp"
#include "editor/clipboard_controller.hpp"

#include "modal_files.hpp"
#include "file_operation_popup.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <system_error>
#include <utility>

#include "ftxui/component/component_options.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/string.hpp"
#include "ftxui/screen/terminal.hpp"
#include "ui_button.hpp"

namespace textlt {
namespace {

constexpr int kVisibleEntryRows = 16;
constexpr int kEntryNameWidth = 72;
constexpr int kEntrySizeWidth = 12;
constexpr int kEntryDateWidth = 18;
constexpr int kMinDoubleClickMs = 80;
constexpr int kMaxDoubleClickMs = 500;

bool SameDirectory(const std::filesystem::path& left, const std::filesystem::path& right) {
    if (left.empty() || right.empty()) {
        return false;
    }
    if (left.lexically_normal() == right.lexically_normal()) {
        return true;
    }
    std::error_code error;
    return std::filesystem::equivalent(left, right, error);
}

template <typename Directories>
bool ContainsDirectory(const Directories& directories, const std::filesystem::path& path) {
    return std::any_of(directories.begin(), directories.end(), [&](const auto& directory) {
        return SameDirectory(directory, path);
    });
}

std::string FileTypeLabel(FileEntryType type) {
    switch (type) {
        case FileEntryType::Directory:
            return "DIR";
        case FileEntryType::File:
            return "FILE";
        case FileEntryType::Symlink:
            return "LINK";
        case FileEntryType::Other:
            return "OTHER";
    }
    return "OTHER";
}

std::string WithTrailingSeparator(std::filesystem::path path) {
    std::string value = FileManager::PathToUtf8(path.lexically_normal());
    if (!value.empty() && value.back() != '/' && value.back() != '\\') {
        value += std::filesystem::path::preferred_separator;
    }
    return value;
}

std::string FormatModifiedTime(const FileEntry& entry) {
    if (!entry.has_modified_time) {
        return "";
    }
    const auto system_time = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        entry.modified - decltype(entry.modified)::clock::now() +
        std::chrono::system_clock::now());
    const std::time_t time = std::chrono::system_clock::to_time_t(system_time);
    std::tm local_time{};
#ifdef _WIN32
    if (localtime_s(&local_time, &time) != 0) {
        return "";
    }
#else
    if (!localtime_r(&time, &local_time)) {
        return "";
    }
#endif
    std::ostringstream output;
    output << std::put_time(&local_time, "%Y-%m-%d %H:%M");
    return output.str();
}

} // namespace

FilesModalContent::FilesModalContent(
    const Theme* theme,
    FileManager* file_manager,
    StartDirectoryProvider start_directory_provider,
    FavoriteDirectoriesProvider favorite_directories_provider,
    FavoriteDirectoryCallback on_add_favorite_directory,
    FavoriteDirectoryCallback on_remove_favorite_directory,
    CopyPathCallback on_copy_path,
    ConfirmPathCallback on_confirm_path,
    CloseCallback on_close,
    FilesChangedCallback on_files_changed)
    : theme_(theme),
      file_manager_(file_manager),
      start_directory_provider_(std::move(start_directory_provider)),
      favorite_directories_provider_(std::move(favorite_directories_provider)),
      on_add_favorite_directory_(std::move(on_add_favorite_directory)),
      on_remove_favorite_directory_(std::move(on_remove_favorite_directory)),
      on_copy_path_(std::move(on_copy_path)),
      on_confirm_path_(std::move(on_confirm_path)),
      on_close_(std::move(on_close)),
      on_files_changed_(std::move(on_files_changed)) {
    context_menu_theme_ = theme_ ? *theme_ : FallbackTheme();
    context_menu_ = std::make_shared<ContextMenuComponent>(
        context_menu_theme_,
        [this](const std::string& command) { ExecuteContextMenuCommand(command); },
        true);
    RebuildComponents();
}

#include "modal_files/components.cpp"
#include "modal_files/open_load.cpp"
#include "modal_files/operations.cpp"
#include "modal_files/selection_navigation.cpp"
#include "modal_files/events.cpp"
#include "modal_files/render.cpp"
#include "modal_files/wrapper.cpp"

} // namespace textlt
