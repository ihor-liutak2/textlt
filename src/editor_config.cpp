#include "editor_config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <system_error>
#include <utility>

#include "json_utils.hpp"
#include "path_utils.hpp"
#include "windows_environment_path.hpp"

namespace textlt {
namespace {

std::filesystem::path UserConfigDirectory() {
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

std::filesystem::path UserHomeDirectory() {
#ifdef _WIN32
    return WindowsEnvironmentPath(L"USERPROFILE");
#else
    const char* home = std::getenv("HOME");
    if (!home || std::string(home).empty()) {
        return {};
    }
    return std::filesystem::path(home);
#endif
}

std::string Lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::string PathComparisonKey(const std::string& path) {
#ifdef _WIN32
    return Lowercase(path);
#else
    return path;
#endif
}

bool PathsEqual(const std::string& left, const std::string& right) {
    return PathComparisonKey(left) == PathComparisonKey(right);
}

bool WriteConfigAtomically(const std::filesystem::path& path, const EditorConfig& config) {
    Json root = {
        {"show_line_numbers", config.show_line_numbers},
        {"show_file_explorer", config.show_file_explorer},
        {"show_notes_sidebar", config.show_notes_sidebar},
        {"sidebar_width", config.sidebar_width},
        {"show_actions_sidebar", config.show_actions_sidebar},
        {"notes_editor_columns", config.notes_editor_columns},
        {"smart_word_wrap", config.smart_word_wrap},
        {"syntax_highlighting", config.syntax_highlighting},
        {"auto_pairing", config.auto_pairing},
        {"auto_indent", config.auto_indent},
        {"search_match_case", config.search_match_case},
        {"search_whole_word", config.search_whole_word},
        {"tab_size", config.tab_size},
        {"active_theme_name", config.active_theme_name},
        {"theme_color_overrides", config.theme_color_overrides},
        {"tts_audio_player_id", config.tts_audio_player_id.empty() ? "auto" : config.tts_audio_player_id},
        {"tts_audio_player_command", config.tts_audio_player_command},
        {"tts_player_voice_id", config.tts_player_voice_id},
        {"ai_active_provider", config.ai_active_provider},
        {"ai_providers", Json::object()},
        {"distraction_enabled", config.distraction_mode.enabled},
        {"distraction_column_count", config.distraction_mode.column_count},
        {"distraction_column_width", config.distraction_mode.column_width},
        {"distraction_column_gap", config.distraction_mode.column_gap},
        {"distraction_top_padding", config.distraction_mode.top_padding},
        {"distraction_bottom_padding", config.distraction_mode.bottom_padding},
        {"file_modal_directories", Json::array()},
        {"recent_sheet_functions", config.recent_sheet_functions},
    };
    for (const std::string& directory : config.file_modal_directories_) {
        root["file_modal_directories"].push_back(directory);
    }
    for (const auto& [id, profile] : config.ai_providers) {
        root["ai_providers"][id] = {
            {"endpoint", profile.endpoint},
            {"api_key", profile.api_key},
            {"model", profile.model},
            {"model_efforts", profile.model_efforts},
        };
        if (id == "opencode") {
            root["ai_providers"][id]["use_go"] = profile.opencode_use_go;
        }
    }
    return WriteJsonAtomically(path, root, true);
}

} // namespace

bool EditorConfig::SetActiveThemeName(const std::string& name) {
    if (name.empty()) {
        return false;
    }

    active_theme_name = name;
    return Persist();
}

bool EditorConfig::AddFileModalDirectory(const std::string& path) {
    const std::string normalized_path = NormalizeDirectoryPath(path);
    if (normalized_path.empty() || IsFileModalDirectory(normalized_path)) {
        return false;
    }

    file_modal_directories_.push_back(normalized_path);
    Persist();
    return true;
}

bool EditorConfig::RemoveFileModalDirectory(const std::string& path) {
    const std::string normalized_path = NormalizeDirectoryPath(path);
    if (normalized_path.empty()) {
        return false;
    }

    auto remaining = file_modal_directories_;
    remaining.erase(
        std::remove_if(
            remaining.begin(),
            remaining.end(),
            [&](const std::string& directory) {
                return PathsEqual(directory, normalized_path);
            }),
        remaining.end());
    if (remaining.size() == file_modal_directories_.size()) {
        return false;
    }

    file_modal_directories_.swap(remaining);
    if (Persist()) {
        return true;
    }
    file_modal_directories_.swap(remaining);
    return false;
}

bool EditorConfig::IsFileModalDirectory(const std::string& path) const {
    const std::string normalized_path = NormalizeDirectoryPath(path);
    if (normalized_path.empty()) {
        return false;
    }
    return std::find_if(
        file_modal_directories_.begin(),
        file_modal_directories_.end(),
        [&](const std::string& directory) {
            return PathsEqual(directory, normalized_path);
        }) != file_modal_directories_.end();
}

void EditorConfig::SetConfigPath(std::filesystem::path path) {
    config_path_ = std::move(path);
}

bool EditorConfig::Persist() const {
    const std::filesystem::path primary_path =
        config_path_.empty() ? DefaultConfigPath() : config_path_;
    if (WriteConfigAtomically(primary_path, *this)) {
        return true;
    }

    const std::filesystem::path fallback_path = FallbackConfigPath();
    if (!fallback_path.empty() && fallback_path != primary_path) {
        return WriteConfigAtomically(fallback_path, *this);
    }
    return false;
}

std::filesystem::path EditorConfig::DefaultConfigPath() {
    const std::filesystem::path config_directory = UserConfigDirectory();
    if (config_directory.empty()) {
        return "config.json";
    }
    return config_directory / "config.json";
}

std::filesystem::path EditorConfig::FallbackConfigPath() {
    const std::filesystem::path home = UserHomeDirectory();
    if (home.empty()) {
        return {};
    }
    return home / ".textlt_config.json";
}

std::string EditorConfig::NormalizeDirectoryPath(const std::string& path) {
    if (path.empty()) {
        return {};
    }

    std::error_code error;
    std::filesystem::path normalized_path =
        std::filesystem::absolute(PathFromUtf8(path), error);
    if (error) {
        return {};
    }

    normalized_path = std::filesystem::weakly_canonical(normalized_path, error);
    if (error) {
        normalized_path = normalized_path.lexically_normal();
    }
    return Utf8FromPath(normalized_path);
}

} // namespace textlt
