#include <algorithm>
#include <stdexcept>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

#include "actions/action_repository.hpp"
#include "actions/action_serializer.hpp"
#include "actions/action_variable_resolver.hpp"
#include "json_utils.hpp"

using namespace textlt::actions;

#define Check(condition) do { \
    std::cerr << "Line " << __LINE__ << ": " << #condition << '\n'; \
    if (!(condition)) { \
        throw std::runtime_error(std::string(#condition) + " (" + error + ")"); \
    } \
} while (false)

static void CheckMerge(ActionRepository& repo, const std::string& source, const std::string& target,
    bool expect_ok, std::size_t expect_group_count, const std::string& expect_target_name,
    std::vector<std::string> expect_page_names, std::string& error) {
    const bool ok = repo.MergeGroups(source, target, error);
    Check(ok == expect_ok);
    const auto& groups = repo.Data().groups;
    Check(groups.size() == expect_group_count);
    if (expect_group_count == 1) {
        Check(groups.front().id == target);
        Check(groups.front().name == expect_target_name);
        std::vector<std::string> names;
        for (const auto& page : groups.front().pages) names.push_back(page.name);
        Check(names == expect_page_names);
    }
}

int main() try {
    const auto root = std::filesystem::temp_directory_path() / ("textlt-actions-" + GenerateActionId());
    const auto path = root / "actions.json";
    ActionRepository repository(path);
    std::string error, group, page, first, second;
    Check(repository.Load(error));
    Check(repository.CreateGroup("Development commands with an unrestricted name", group, error));
    Check(repository.CreatePage(group, "A page name that may wrap naturally", page, error));
    Check(repository.CreateItem(group, page, {"", "Unicode", "description", "echo Привіт\r\n第二行"}, first, error));
    Check(repository.CreateItem(group, page, {"", "Second", "", "two\nlines"}, second, error));
    Check(repository.MoveItem(group, page, second, -1, error));
    Check(repository.Data().groups.front().pages.front().items.front().id == second);
    ActionItem edited = repository.Data().groups.front().pages.front().items.front();
    edited.title = "Edited"; Check(repository.UpdateItem(group, page, edited, error));

    ActionRepository reloaded(path); Check(reloaded.Load(error));
    const auto& loaded = reloaded.Data().groups.front().pages.front();
    Check(loaded.items.front().title == "Edited");
    Check(loaded.items.back().tabs.front().content == "echo Привіт\r\n第二行");

    Check(reloaded.AppendItems(group, page, {
        {"", "database.host", "", "localhost"},
        {"", "database.port", "", "5432"},
    }, error));
    const auto& imported = reloaded.Data().groups.front().pages.front().items;
    Check(imported.size() == 4);
    Check(imported[2].title == "database.host" && imported[2].tabs.front().content == "localhost");
    Check(imported[3].title == "database.port" && imported[3].tabs.front().content == "5432");

    // Find/Replace applies grouped text edits in one repository commit, with
    // descending offsets preserving positions for repeated matches.
    const auto revision_before_replace = reloaded.Revision();
    Check(reloaded.ApplyTextEdits(group, page, {
        {first, 0, ActionField::Content, 5, std::string("Привіт").size(), "Hello"},
        {first, 0, ActionField::Content, 0, 4, "run"},
        {first, 0, ActionField::Title, 0, std::string("Unicode").size(), "Localized"},
    }, error));
    Check(reloaded.Revision() == revision_before_replace + 1);
    const auto& replaced = reloaded.Data().groups.front().pages.front().items;
    const auto replaced_first = std::find_if(replaced.begin(), replaced.end(),
        [&](const ActionItem& item) { return item.id == first; });
    Check(replaced_first != replaced.end());
    Check(replaced_first->title == "Localized");
    Check(replaced_first->tabs.front().content == "run Hello\r\n第二行");

    const ActionsDocument before = reloaded.Data();
    ActionRepository failing(path, [](const auto&, const auto&, std::string& message) {
        message = "injected failure"; return false;
    });
    Check(failing.Load(error));
    std::string unused;
    Check(!failing.CreateGroup("Must not commit", unused, error));
    Check(failing.Data().groups.size() == before.groups.size());
    std::string new_page;
    Check(!failing.CreateItem(group, "", {"", "Must not commit", "", "test"},
        unused, error, &new_page));
    Check(new_page.empty());
    Check(failing.Data().groups.front().pages.size() == before.groups.front().pages.size());
    ActionRepository still_valid(path); Check(still_valid.Load(error));
    Check(still_valid.Data().groups.size() == before.groups.size());

    // Soft delete: the page moves to the "Deleted" group; deleting from there
    // is permanent.
    std::string soft_page;
    Check(still_valid.CreatePage(group, "To be deleted", soft_page, error));
    Check(still_valid.SoftDeletePage(group, soft_page, error));
    const ActionGroup* trash_group = nullptr;
    for (const auto& entry : still_valid.Data().groups) if (entry.trash) trash_group = &entry;
    Check(trash_group != nullptr && trash_group->name == "Deleted");
    Check(trash_group->pages.size() == 1 && trash_group->pages.front().id == soft_page);
    Check(still_valid.Data().groups.size() == before.groups.size() + 1);

    ActionRepository trashed(path); Check(trashed.Load(error));
    const ActionGroup* loaded_trash = nullptr;
    for (const auto& entry : trashed.Data().groups) if (entry.trash) loaded_trash = &entry;
    Check(loaded_trash != nullptr && loaded_trash->pages.size() == 1);
    Check(trashed.SoftDeletePage(loaded_trash->id, soft_page, error));
    for (const auto& entry : trashed.Data().groups)
        for (const auto& page_entry : entry.pages) Check(page_entry.id != soft_page);

    // hide_text survives serialization.
    std::string hidden;
    Check(trashed.CreateItem(group, page, {"", "Secret", "", "token", true}, hidden, error));
    ActionRepository verify(path); Check(verify.Load(error));
    bool hidden_ok = false;
    for (const auto& entry : verify.Data().groups)
        for (const auto& page_entry : entry.pages)
            for (const auto& item_entry : page_entry.items)
                if (item_entry.id == hidden)
                    hidden_ok = item_entry.tabs.front().hide_text &&
                        item_entry.tabs.front().content == "token";
    Check(hidden_ok);

    // Merge: source pages move into target; clashing page names are renumbered
    // with " (1)", " (2)", ...; the source group is removed.
    {
        const auto merge_root =
            std::filesystem::temp_directory_path() / ("textlt-actions-merge-" + GenerateActionId());
        const auto merge_path = merge_root / "actions.json";
        ActionRepository repo(merge_path);
        Check(repo.Load(error));
        std::string g1, g2, p1, p2, p3, unused;
        Check(repo.CreateGroup("Deploy", g1, error));
        Check(repo.CreatePage(g1, "Main", p1, error));
        Check(repo.CreateItem(g1, p1, {"", "a", "", "one"}, unused, error));
        Check(repo.CreateGroup("Deploy (1)", g2, error));
        Check(repo.CreatePage(g2, "Main", p2, error));
        Check(repo.CreatePage(g2, "Extra", p3, error));
        Check(repo.CreateItem(g2, p2, {"", "b", "", "two"}, unused, error));
        Check(repo.CreateItem(g2, p3, {"", "c", "", "three"}, unused, error));

        CheckMerge(repo, g1, g2, true, 1, "Deploy (1)", {"Main", "Extra", "Main (1)"}, error);

        const auto& merged = repo.Data().groups.front();
        bool main_has_b = false, main1_has_a = false;
        for (const auto& pg : merged.pages) {
            for (const auto& item : pg.items) {
                if (pg.name == "Main" && item.tabs.front().content == "two") main_has_b = true;
                if (pg.name == "Main (1)" && item.tabs.front().content == "one") main1_has_a = true;
            }
        }
        Check(main_has_b && main1_has_a);

        // Merging into itself fails.
        Check(!repo.MergeGroups(g2, g2, error));
        std::filesystem::remove_all(merge_root);
    }

    // A legacy file with no schema_version is migrated immediately, with its
    // original bytes retained in a one-time backup.
    {
        const auto migration_root = std::filesystem::temp_directory_path() /
            ("textlt-actions-migration-" + GenerateActionId());
        const auto migration_path = migration_root / "actions.json";
        std::filesystem::create_directories(migration_root);
        {
            std::ofstream legacy(migration_path, std::ios::binary);
            legacy << R"({
                "format": "textlt-actions",
                "groups": [{"id":"g","name":"Legacy","pages":[
                    {"id":"p","name":"Commands","items":[
                        {"id":"i","title":"Legacy action","description":"Old caption","content":"legacy body","hide_text":true}
                    ]}
                ]}]
            })";
        }
        const auto backup_path = std::filesystem::path(
            migration_path.string() + ".v1.bak");
        ActionRepository migrated_repo(migration_path);
        Check(migrated_repo.Load(error));
        Check(migrated_repo.LastWarning().empty());
        Check(std::filesystem::exists(backup_path));
        const auto& migrated_item =
            migrated_repo.Data().groups.front().pages.front().items.front();
        Check(migrated_repo.Data().schema_version == 3);
        Check(migrated_item.tabs.size() == 1);
        Check(migrated_item.tabs.front().caption == "Old caption");
        Check(migrated_item.tabs.front().content == "legacy body");
        Check(migrated_item.tabs.front().hide_text);
        {
            std::ifstream converted_file(migration_path, std::ios::binary);
            const textlt::Json converted_json = textlt::Json::parse(converted_file);
            Check(converted_json["schema_version"] == 3);
            Check(converted_json["groups"][0]["pages"][0]["items"][0]["tabs"].size() == 1);
        }

        ActionsDocument two_tab_document;
        two_tab_document.groups.push_back({"g2", "Four tabs", std::nullopt,
            false, {{"p2", "Page", {ActionItem::WithTabs("i2", "Deploy", {
                {"Debug", "make debug", false},
                {"Release", "make release", true},
                {"Test", "make test", false},
                {"Prod", "make prod", false},
            })}}}});
        const auto two_tab_path = migration_root / "four-tabs.json";
        Check(ActionSerializer::Save(two_tab_path, two_tab_document, error));
        ActionsDocument two_tab_loaded;
        Check(ActionSerializer::Load(two_tab_path, two_tab_loaded, error));
        const auto& two_tab_item = two_tab_loaded.groups.front().pages.front().items.front();
        Check(two_tab_item.tabs.size() == 4);
        Check(two_tab_item.tabs[1].caption == "Release");
        Check(two_tab_item.tabs[1].content == "make release");
        Check(two_tab_item.tabs[1].hide_text);
        Check(two_tab_item.tabs[3].caption == "Prod");
        ActionRepository two_tab_repo(two_tab_path);
        Check(two_tab_repo.Load(error));
        Check(two_tab_repo.ApplyTextEdits("g2", "p2", {
            {"i2", 1, ActionField::Caption, 0, 7, "Production"},
            {"i2", 1, ActionField::Content, 5, 7, "production"},
        }, error));
        const auto& edited_tabs = two_tab_repo.Data().groups.front().pages.front().items.front().tabs;
        Check(edited_tabs[0].caption == "Debug");
        Check(edited_tabs[1].caption == "Production");
        Check(edited_tabs[1].content == "make production");

        // v2 has the same tab layout. The only change to an existing library
        // is its schema version. Retrying the migration keeps the original backup.
        const auto v2_path = migration_root / "v2-actions.json";
        const auto v2_backup = migration_root / "v2-actions.json.v2.bak";
        auto expected_v3 = textlt::LoadJsonValue(two_tab_path);
        auto original_v2 = expected_v3;
        original_v2["schema_version"] = 2;
        const std::string original_bytes = original_v2.dump() + '\n';
        std::ofstream(v2_path, std::ios::binary) << original_bytes;

        std::filesystem::create_directory(v2_backup);
        ActionRepository blocked(v2_path);
        Check(blocked.Load(error));
        Check(!blocked.LastWarning().empty());
        Check(!blocked.RenamePage("g2", "p2", "Blocked", error));
        Check(textlt::LoadJsonValue(v2_path) == original_v2);
        std::filesystem::remove(v2_backup);

        int writes = 0;
        ActionRepository v2_repo(v2_path, [&](const auto& destination, const auto& document,
                                             std::string& message) {
            if (++writes == 1) {
                message = "injected migration write failure";
                return false;
            }
            return ActionSerializer::Save(destination, document, message);
        });
        Check(v2_repo.Load(error));
        Check(!v2_repo.LastWarning().empty());
        Check(v2_repo.Data().schema_version == 3);
        Check(textlt::LoadJsonValue(v2_path) == original_v2);
        Check(v2_repo.Load(error));
        Check(v2_repo.LastWarning().empty());
        Check(textlt::LoadJsonValue(v2_path) == expected_v3);
        {
            std::ifstream backup(v2_backup, std::ios::binary);
            const std::string backup_bytes((std::istreambuf_iterator<char>(backup)), {});
            Check(backup_bytes == original_bytes);
        }
        Check(v2_repo.Load(error));
        Check(writes == 2);

        const auto future_path = migration_root / "future-actions.json";
        auto future_document = expected_v3;
        future_document["schema_version"] = 4;
        Check(textlt::WriteJsonAtomically(future_path, future_document));
        ActionRepository future_repo(future_path);
        Check(!future_repo.Load(error));
        Check(!future_repo.Save(error));
        Check(textlt::LoadJsonValue(future_path) == future_document);
        std::filesystem::remove_all(migration_root);
    }

    {
        const auto variables_path = root / "variables.json";
        ActionRepository repo(variables_path);
        std::string group_id, page_id, action_id;
        Check(repo.CreateGroup("Variables", group_id, error));
        Check(repo.CreatePage(group_id, "Reports", page_id, error));
        Check(repo.CreateItem(group_id, page_id, {"", "Report", "", "@total@ @date@ @label@ @@literal@@\n"},
            action_id, error));
        ActionVariables variables;
        variables.definitions = {
            {"quantity-id", "кількість", "12"},
            {"total-id", "total", "=ROUND(@кількість@*12.5,2)"},
            {"date-id", "date", "=TEXT(DATE(2026,12,11)+7,\"dd.mm.yyyy\")"},
            {"label-id", "label", "=IF(@total@>100,UPPER(\"звіт\"),\"@literal@\")"},
            {"path-id", "path", "=TEXTJOIN(\"/\",TRUE,\"reports\",@date@)"},
            {"code-id", "code", "007"},
            {"cycle-id", "cycle", "=@cycle@+1"},
            {"unknown-id", "unknown", "=@missing@+1"},
        };
        variables.options = {{"staging", "環境設定版本", {{"quantity-id", "4"}, {"date-id", ""}}}};
        variables.active_option = "staging";
        Check(repo.UpdatePageVariables(group_id, page_id, variables, error));
        ActionRepository reopened(variables_path);
        Check(reopened.Load(error));
        const auto& page = reopened.Data().groups[0].pages[0];
        Check(page.variables.active_option == "staging");
        Check(page.variables.options[0].overrides.at("date-id").empty());
        ActionVariableResolver defaults(page.variables, kDefaultActionOption);
        Check(defaults.Resolve(page.items[0].tabs[0].content, error) == "150 18.12.2026 ЗВІТ @literal@\n");
        Check(defaults.Resolve("@path@/@code@", error) == "reports/18.12.2026/007");
        ActionVariableResolver staging(page.variables, page.variables.active_option);
        Check(staging.Resolve(page.items[0].tabs[0].content, error) == "50  @literal@ @literal@\n");
        Check(!staging.Resolve("@cycle@", error) && error.find("Circular") != std::string::npos);
        Check(!staging.Resolve("@unknown@", error) && error.find("@missing@") != std::string::npos);
        Check(!staging.Resolve("@bad name@", error) && error.find("環境設定版本") != std::string::npos);

        variables.definitions[1].name = "amount";
        Check(reopened.UpdatePageVariables(group_id, page_id, variables, error));
        const auto& renamed = reopened.Data().groups[0].pages[0];
        Check(renamed.items[0].tabs[0].content.find("@amount@") == 0);
        Check(renamed.variables.definitions[3].input == "=IF(@amount@>100,UPPER(\"звіт\"),\"@literal@\")");
        auto invalid = renamed.variables;
        invalid.options[0].name += "X";
        Check(!reopened.UpdatePageVariables(group_id, page_id, invalid, error));
        invalid = renamed.variables;
        for (int i = 0; i < 5; ++i) {
            const auto name = std::to_string(i);
            invalid.options.push_back({name, name, {}});
        }
        Check(!reopened.UpdatePageVariables(group_id, page_id, invalid, error));
        ActionVariableResolver legacy({}, kDefaultActionOption);
        Check(legacy.Resolve("@amount@ and @@literal@@", error) == "@amount@ and @@literal@@");
    }

    const auto project_actions_path = root / "project-actions.json";
    ActionRepository project_actions(project_actions_path);
    std::string project_group, project_page, project_action, general_group;
    Check(project_actions.EnsureProjectGroup("project-one", "Before", project_group, error));
    Check(project_actions.CreateGroup("Before", general_group, error));
    Check(project_actions.CreatePage(project_group, "Commands", project_page, error));
    Check(project_actions.CreateItem(
        project_group, project_page, {"", "Build", "", "make"}, project_action, error));
    Check(project_actions.UpdateProjectGroupName("project-one", "After", error));

    ActionRepository renamed_actions(project_actions_path);
    Check(renamed_actions.Load(error));
    const auto& renamed_group = renamed_actions.Data().groups.front();
    Check(renamed_group.id == project_group && renamed_group.name == "After");
    Check(renamed_group.pages.front().id == project_page);
    Check(renamed_group.pages.front().items.front().id == project_action);
    Check(renamed_actions.Data().groups.back().name == "Before");

    Check(!renamed_actions.DeleteGroup(project_group, error));
    Check(renamed_actions.DetachProjectGroup("project-one", error));
    Check(renamed_actions.DetachProjectGroup("project-one", error));
    ActionRepository detached_actions(project_actions_path);
    Check(detached_actions.Load(error));
    const auto& detached_group = detached_actions.Data().groups.front();
    Check(detached_group.id == project_group && detached_group.name == "After");
    Check(!detached_group.project_id && !detached_group.auto_named);
    Check(detached_group.pages.front().items.front().id == project_action);
    Check(detached_actions.DeleteGroup(project_group, error));
    Check(detached_actions.Data().groups.size() == 1);
    Check(detached_actions.Data().groups.front().id == general_group);

    std::filesystem::remove_all(root);
} catch (const std::exception& error) {
    std::cerr << "Action repository test failed: " << error.what() << '\n';
    return 1;
}
