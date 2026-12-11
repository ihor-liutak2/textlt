#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include "actions/action_model.hpp"

namespace textlt::actions {

enum class ActionField {
    Title,
    Caption,
    Content,
};

struct ActionTextEdit {
    std::string item_id;
    int tab_index = 0; // ignored for Title
    ActionField field = ActionField::Title;
    std::size_t byte = 0;
    std::size_t length = 0;
    std::string replacement;
};

class ActionRepository {
public:
    using Writer = std::function<bool(const std::filesystem::path&,
        const ActionsDocument&, std::string&)>;

    explicit ActionRepository(std::filesystem::path path = {}, Writer writer = {});
    bool Load(std::string& error);
    bool Save(std::string& error) const;
    const ActionsDocument& Data() const { return data_; }
    std::uint64_t Revision() const { return revision_; }
    // Non-fatal message from the last Load, for example when an older file was
    // migrated in memory but could not be rewritten immediately.
    const std::string& LastWarning() const { return warning_; }

    bool CreateGroup(const std::string& name, std::string& id, std::string& error);
    bool RenameGroup(const std::string& id, const std::string& name, std::string& error);
    bool DeleteGroup(const std::string& id, std::string& error);
    bool MoveGroup(const std::string& id, int delta, std::string& error);
    // Merge all pages of source into target, renaming pages that clash with
    // existing target page names (appends " (1)", " (2)", ...), then removes
    // the source group. Project groups can be removed when they are the source.
    bool MergeGroups(const std::string& source_id,
        const std::string& target_id, std::string& error);
    bool CreatePage(const std::string& group_id, const std::string& name,
        std::string& id, std::string& error);
    bool RenamePage(const std::string& group_id, const std::string& id,
        const std::string& name, std::string& error);
    bool UpdatePageVariables(const std::string& group_id, const std::string& page_id,
        ActionVariables variables, std::string& error);
    bool DeletePage(const std::string& group_id, const std::string& id,
        std::string& error);
    // Soft delete: moves the page to the trash group ("Deleted"). Pages that
    // already live in the trash group are deleted permanently.
    bool SoftDeletePage(const std::string& group_id, const std::string& id,
        std::string& error);
    bool MovePage(const std::string& group_id, const std::string& id,
        int delta, std::string& error);
    // An empty page_id and a created_page_id output allow adding to a new page.
    bool CreateItem(const std::string& group_id, const std::string& page_id,
        ActionItem item, std::string& id, std::string& error,
        std::string* created_page_id = nullptr, std::string_view after_item_id = {});
    bool AppendItems(const std::string& group_id, const std::string& page_id,
        std::vector<ActionItem> items, std::string& error);
    bool UpdateItem(const std::string& group_id, const std::string& page_id,
        const ActionItem& item, std::string& error);
    // Append selected active tabs from source to target and remove source in
    // one atomic repository commit.
    bool MergeActionTabs(const std::string& group_id, const std::string& page_id,
        const std::string& target_id, const std::string& source_id,
        const std::vector<std::size_t>& source_tabs, std::string& error);
    bool RenameItem(const std::string& group_id, const std::string& page_id,
        const std::string& id, const std::string& title, std::string& error);
    bool ApplyTextEdits(const std::string& group_id, const std::string& page_id,
        std::vector<ActionTextEdit> edits, std::string& error);
    bool DeleteItem(const std::string& group_id, const std::string& page_id,
        const std::string& id, std::string& error);
    bool MoveItem(const std::string& group_id, const std::string& page_id,
        const std::string& id, int delta, std::string& error);
    bool EnsureProjectGroup(const std::string& project_id,
        const std::string& project_name, std::string& group_id, std::string& error);
    bool UpdateProjectGroupName(const std::string& project_id,
        const std::string& project_name, std::string& error);
    bool DetachProjectGroup(const std::string& project_id, std::string& error);
    bool ConvertGroupToGeneral(const std::string& group_id, std::string& error);

    static std::filesystem::path DefaultPath();

private:
    bool Write(const ActionsDocument& document, std::string& error) const;
    bool Commit(ActionsDocument candidate, std::string& error);
    static ActionGroup* FindGroup(ActionsDocument& data, const std::string& id);
    static ActionPage* FindPage(ActionGroup& group, const std::string& id);
    std::filesystem::path path_;
    Writer writer_;
    ActionsDocument data_;
    mutable int source_schema_version_ = kActionsSchemaVersion;
    bool load_failed_ = false;
    std::uint64_t revision_ = 0;
    std::string warning_;
};

} // namespace textlt::actions
