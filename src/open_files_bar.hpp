#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "context_menu_component.hpp"
#include "ftxui/component/component_base.hpp"

namespace textlt {

class DocumentWorkspace;
class DocumentSession;
struct Theme;

class OpenFilesBar : public ftxui::ComponentBase {
public:
    static constexpr int kMinTabWidth = 20;
    static constexpr int kMaxTabWidth = 35;
    static constexpr int kTabSpacing = 3;
    static constexpr int kTabRows = 2;
    static constexpr int kBottomSpacing = 1;

    using SessionAction = std::function<void(size_t)>;
    using PathAction = std::function<void(const std::filesystem::path&)>;

    OpenFilesBar(const DocumentWorkspace& workspace, const Theme& theme,
        SessionAction activate, SessionAction close,
        PathAction copy_path = {}, PathAction browse_directory = {},
        std::function<std::filesystem::path()> project_root = {});

    ftxui::Element OnRender() override;
    bool OnEvent(ftxui::Event event) override;
    ftxui::Element RenderFileList();
    ftxui::Element RenderContextMenu();
    void OpenFileList();
    void CloseFileList();
    void CloseContextMenu();
    void ClearHitboxes();
    bool IsFileListOpen() const;
    bool HasOpenContextMenu() const;

private:
    class TabRows;

    struct TabHit {
        ftxui::Box box;
        std::optional<size_t> session_index;
        bool has_close;
    };

    void OpenFileList(const std::vector<size_t>& indices, int x, int y);
    void OpenTabContextMenu(size_t index, int x, int y);
    void ExecuteTabContextCommand(const std::string& command);

    const DocumentWorkspace& workspace_;
    const Theme& theme_;
    SessionAction activate_;
    SessionAction close_;
    PathAction copy_path_;
    PathAction browse_directory_;
    std::function<std::filesystem::path()> project_root_;
    ContextMenuComponent file_list_;
    ContextMenuComponent tab_context_menu_;
    std::shared_ptr<DocumentSession> context_session_;
    ftxui::Box box_{1, 0, 1, 0};
    std::vector<TabHit> tabs_;
    std::vector<size_t> hidden_;
};

} // namespace textlt
