#include "actions/actions_workspace_component.hpp"

#include "actions/action_snapshot.hpp"
#include "actions/action_variable_resolver.hpp"
#include "editor/clipboard_controller.hpp"
#include <algorithm>
#include <cctype>
#include <exception>

#include "find_replace/literal_matcher.hpp"
#include "ftxui/component/animation.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/component_options.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/string.hpp"
#include "ftxui/screen/terminal.hpp"
#include "ui_button.hpp"
#include "ui_selectable_input.hpp"

namespace textlt::actions {
namespace {

ftxui::Color BorderColor(const Theme& theme) {
    // Same approach as SidebarBorderColor in sidebar_component.cpp.
    if (theme.IsLight()) return ftxui::Color::RGB(70, 70, 70);
    return theme.gutter;
}

constexpr int kMouseWheelScrollItems = 3;
constexpr size_t kItemsScrollbarColumns = 2;
constexpr int kActionContentPreviewRows = 5;
constexpr int kActionActiveMarkerWidth = 1;
constexpr size_t kActionMetadataFirstRowCharacters = 25;
constexpr auto kCopyCaptionFlashDuration = std::chrono::milliseconds(400);
// Mask for items with "hide text": a solid large circle, shown 8 times in tiles.
const std::string kHiddenContentMask = "⬤⬤⬤⬤⬤⬤⬤⬤";

class ActionEndMarkerNode final : public ftxui::Node {
public:
    ActionEndMarkerNode(ftxui::Element content, bool active,
        ftxui::Color color, ftxui::Color title_background,
        std::shared_ptr<std::vector<int>> header_rows, size_t header_index)
        : ftxui::Node({std::move(content)}), active_(active), color_(color),
          title_background_(title_background),
          header_rows_(std::move(header_rows)), header_index_(header_index) {}

    void ComputeRequirement() override {
        children_.front()->ComputeRequirement();
        requirement_ = children_.front()->requirement();
        requirement_.min_x += kActionActiveMarkerWidth;
    }

    void SetBox(ftxui::Box box) override {
        ftxui::Node::SetBox(box);
        ftxui::Box content_box = box;
        content_box.x_min += kActionActiveMarkerWidth;
        children_.front()->SetBox(content_box);
        if (header_index_ < header_rows_->size())
            (*header_rows_)[header_index_] = box.y_min;
    }

    void Render(ftxui::Screen& screen) override {
        children_.front()->Render(screen);
        // Keep the title highlight continuous behind the left-side marker.
        if (screen.stencil.Contain(box_.x_min, box_.y_min))
            screen.CellAt(box_.x_min, box_.y_min).background_color =
                title_background_;
        if (!active_) return;
        for (int y = box_.y_min; y <= box_.y_max; ++y) {
            if (!screen.stencil.Contain(box_.x_min, y)) continue;
            ftxui::Cell& cell = screen.CellAt(box_.x_min, y);
            cell.character = "│";
            cell.foreground_color = color_;
        }
    }

private:
    bool active_ = false;
    ftxui::Color color_;
    ftxui::Color title_background_;
    std::shared_ptr<std::vector<int>> header_rows_;
    size_t header_index_ = 0;
};

ftxui::Element WithActionEndMarker(
    ftxui::Element content, bool active, ftxui::Color color,
    ftxui::Color title_background,
    const std::shared_ptr<std::vector<int>>& header_rows, size_t header_index) {
    return std::make_shared<ActionEndMarkerNode>(
        std::move(content), active, color, title_background, header_rows,
        header_index);
}

class HeaderBackgroundNode final : public ftxui::Node {
public:
    HeaderBackgroundNode(ftxui::Element scrollbar,
        std::shared_ptr<std::vector<int>> header_rows, ftxui::Color color)
        : ftxui::Node({std::move(scrollbar)}),
          header_rows_(std::move(header_rows)), color_(color) {}

    void ComputeRequirement() override {
        children_.front()->ComputeRequirement();
        requirement_ = children_.front()->requirement();
    }

    void SetBox(ftxui::Box box) override {
        ftxui::Node::SetBox(box);
        children_.front()->SetBox(box);
    }

    void Render(ftxui::Screen& screen) override {
        children_.front()->Render(screen);
        for (const int y : *header_rows_) {
            if (y < box_.y_min || y > box_.y_max) continue;
            for (int x = box_.x_min; x <= box_.x_max; ++x) {
                if (screen.stencil.Contain(x, y))
                    screen.CellAt(x, y).background_color = color_;
            }
        }
    }

private:
    std::shared_ptr<std::vector<int>> header_rows_;
    ftxui::Color color_;
};

ftxui::Element ExtendHeaderBackground(ftxui::Element scrollbar,
    const std::shared_ptr<std::vector<int>>& header_rows, ftxui::Color color) {
    return std::make_shared<HeaderBackgroundNode>(
        std::move(scrollbar), header_rows, color);
}

std::pair<size_t, size_t> LineBounds(const std::string& text, size_t offset) {
    offset = std::min(offset, text.size());
    const size_t start = text.rfind('\n', offset == 0 ? 0 : offset - 1);
    const size_t line_start = start == std::string::npos ? 0 : start + 1;
    size_t line_end = text.find('\n', offset);
    if (line_end == std::string::npos) line_end = text.size();
    return {line_start, line_end};
}

// Same thumb geometry as the notes editor scrollbar.
struct ScrollThumb {
    bool needed = false;
    size_t thumb_height = 0;
    size_t track_space = 0;
    size_t thumb_top = 0;
};

ScrollThumb ComputeScrollThumb(
    size_t visible_rows, size_t visible_items, size_t total_items,
    size_t scroll, size_t max_scroll) {
    ScrollThumb thumb;
    thumb.needed = total_items > visible_items && visible_rows > 0;
    thumb.thumb_height = thumb.needed
        ? std::min(visible_rows, std::max<size_t>(visible_rows >= 2 ? 2 : 1,
              (visible_rows * visible_items) / std::max<size_t>(1, total_items)))
        : visible_rows;
    thumb.track_space = visible_rows > thumb.thumb_height
        ? visible_rows - thumb.thumb_height : 0;
    thumb.thumb_top = thumb.needed && max_scroll > 0 && thumb.track_space > 0
        ? (scroll * thumb.track_space) / max_scroll : 0;
    return thumb;
}

ftxui::Element RenderHighlightedLine(const Theme& theme,
    const std::string& line, size_t line_offset, size_t match_start,
    size_t match_length) {
    using namespace ftxui;
    Elements parts;
    parts.push_back(ftxui::text(" "));
    const bool overlaps = match_length > 0 &&
        match_start < line_offset + line.size() &&
        match_start + match_length > line_offset;
    if (!overlaps) {
        parts.push_back(ftxui::text(line));
        return hbox(std::move(parts));
    }
    const size_t begin = std::max(match_start, line_offset) - line_offset;
    const size_t end = std::min(match_start + match_length,
        line_offset + line.size()) - line_offset;
    if (begin > 0) parts.push_back(ftxui::text(line.substr(0, begin)));
    parts.push_back(ftxui::text(line.substr(begin, end - begin)) |
        bgcolor(theme.active_match_bg) | color(theme.selection_fg));
    if (end < line.size()) parts.push_back(ftxui::text(line.substr(end)));
    return hbox(std::move(parts));
}

template <typename T>
int IndexById(const std::vector<T>& values, const std::string& id) {
    const auto found = std::find_if(values.begin(), values.end(),
        [&](const T& value) { return value.id == id; });
    return found == values.end() ? -1 : static_cast<int>(std::distance(values.begin(), found));
}

std::string BaseGroupName(const std::string& name) {
    // Strip a trailing " (N)" suffix so "Foo" and "Foo (1)" share base "Foo".
    const size_t paren = name.rfind(" (");
    if (paren == std::string::npos) return name;
    const size_t end = name.size();
    if (end > 0 && name[end - 1] == ')') {
        const std::string inner = name.substr(paren + 2, end - paren - 3);
        if (!inner.empty() &&
            std::all_of(inner.begin(), inner.end(),
                [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
            return name.substr(0, paren);
        }
    }
    return name;
}

bool HasNumberedSuffix(const std::string& name) {
    return BaseGroupName(name) != name;
}

} // namespace

ActionsWorkspaceComponent::ActionsWorkspaceComponent(const Theme* theme,
    StatusCallback status, ClipboardCallback clipboard,
    GroupsChangedCallback groups_changed, std::filesystem::path storage_path)
    : theme_(theme), status_(std::move(status)), clipboard_(std::move(clipboard)),
      groups_changed_(std::move(groups_changed)), repository_(std::move(storage_path)),
      context_menu_(theme) {
    name_selection_ = std::make_shared<InputSelection>();
    name_component_ = MakeSelectableInput(name_input_, name_selection_->cursor, "name",
        ftxui::InputOption{}, name_selection_);
    Add(name_component_);
    action_editor_modal_ = std::make_unique<textlt::ActionEditorModal>(
        theme_, [this](const ActionItem& item, std::string& error) {
            std::string created_id;
            std::string created_page_id;
            const bool saved = item.id.empty()
                ? repository_.CreateItem(
                      selected_group_id_, SelectedPage() ? selected_page_id_ : std::string{},
                      item, created_id, error, &created_page_id)
                : repository_.UpdateItem(
                      selected_group_id_, selected_page_id_, item, error);
            if (!saved) return false;
            if (!created_page_id.empty()) {
                selected_page_id_ = std::move(created_page_id);
                item_scroll_ = 0;
            }
            if (!created_id.empty()) selected_item_id_ = created_id;
            NormalizeSelection();
            if (groups_changed_) groups_changed_();
            Notify(NotificationType::Success, item.id.empty() ? "Action added" : "Action saved");
            TakeFocus();
            return true;
        }, [this](NotificationType type, std::string message) { Notify(type, message); });
    Add(action_editor_modal_->View());
    variables_modal_ = std::make_unique<textlt::ActionVariablesModal>(theme_);
    Add(variables_modal_->View());
    std::string error;
    if (!repository_.Load(error)) Notify("Actions load failed: " + error);
    else if (!repository_.LastWarning().empty()) Notify(repository_.LastWarning());
    NormalizeSelection();
}

void ActionsWorkspaceComponent::Open() { context_menu_.Close(); NormalizeSelection(); TakeFocus(); }
bool ActionsWorkspaceComponent::Save(std::string& error) const { return repository_.Save(error); }

void ActionsWorkspaceComponent::SetProjectContext(
    std::optional<std::pair<std::string, std::string>> project) {
    project_ = std::move(project);
    if (!project_) return;
    std::string id, error;
    if (!repository_.EnsureProjectGroup(project_->first, project_->second, id, error)) {
        Notify("Actions project group failed: " + error); return;
    }
    if (groups_changed_) groups_changed_();
}

bool ActionsWorkspaceComponent::UpdateProjectGroupName(const std::string& project_id,
    const std::string& project_name, std::string& error) {
    if (!repository_.UpdateProjectGroupName(project_id, project_name, error)) return false;
    if (project_ && project_->first == project_id) project_->second = project_name;
    return true;
}

bool ActionsWorkspaceComponent::MergeGroupsForNewProject(const std::string& project_id,
    const std::string& project_name, std::string& error) {
    error.clear();
    std::vector<std::string> sources;
    for (const auto& group : repository_.Data().groups) {
        const bool available = !group.project_id ||
            (is_missing_project_ && is_missing_project_(*group.project_id));
        if (!group.trash && available &&
            (group.name == project_name || BaseGroupName(group.name) == project_name)) {
            sources.push_back(group.id);
        }
    }
    if (sources.empty()) return true;

    std::string target;
    if (!repository_.EnsureProjectGroup(project_id, project_name, target, error)) return false;
    for (const auto& source : sources) {
        if (!repository_.MergeGroups(source, target, error)) return false;
        if (selected_group_id_ == source) selected_group_id_ = target;
    }
    return true;
}

bool ActionsWorkspaceComponent::DetachProjectGroup(
    const std::string& project_id, std::string& error) {
    return repository_.DetachProjectGroup(project_id, error);
}

const ActionGroup* ActionsWorkspaceComponent::SelectedGroup() const {
    const auto& groups = repository_.Data().groups;
    const int index = IndexById(groups, selected_group_id_);
    return index < 0 ? nullptr : &groups[static_cast<size_t>(index)];
}
const ActionPage* ActionsWorkspaceComponent::SelectedPage() const {
    const ActionGroup* group = SelectedGroup(); if (!group) return nullptr;
    const int index = IndexById(group->pages, selected_page_id_);
    return index < 0 ? nullptr : &group->pages[static_cast<size_t>(index)];
}
const ActionItem* ActionsWorkspaceComponent::SelectedItem() const {
    const ActionPage* page = SelectedPage(); if (!page) return nullptr;
    const int index = IndexById(page->items, selected_item_id_);
    return index < 0 ? nullptr : &page->items[static_cast<size_t>(index)];
}

void ActionsWorkspaceComponent::NormalizeSelection() {
    const auto& groups = repository_.Data().groups;
    if (IndexById(groups, selected_group_id_) < 0)
        selected_group_id_ = groups.empty() ? "" : groups.front().id;
    const ActionGroup* group = SelectedGroup();
    if (!group) {
        selected_page_id_.clear();
    } else if (!selected_page_id_.empty() &&
        IndexById(group->pages, selected_page_id_) < 0) {
        selected_page_id_ = group->pages.empty() ? "" : group->pages.front().id;
    }
    const ActionPage* page = SelectedPage();
    if (!page || IndexById(page->items, selected_item_id_) < 0)
        selected_item_id_ = !page || page->items.empty() ? "" : page->items.front().id;
}

void ActionsWorkspaceComponent::SelectGroup(const std::string& id) {
    if (IndexById(repository_.Data().groups, id) < 0) return;
    selected_group_id_ = id; selected_page_id_.clear(); selected_item_id_.clear();
    item_scroll_ = 0; NormalizeSelection();
}

void ActionsWorkspaceComponent::SelectPage(
    const std::string& group_id, const std::string& page_id) {
    const int group_index = IndexById(repository_.Data().groups, group_id);
    if (group_index < 0) return;
    const auto& pages = repository_.Data().groups[
        static_cast<size_t>(group_index)].pages;
    if (IndexById(pages, page_id) < 0) return;
    selected_group_id_ = group_id;
    selected_page_id_ = page_id;
    selected_item_id_.clear();
    item_scroll_ = 0;
    NormalizeSelection();
}

void ActionsWorkspaceComponent::Notify(const std::string& message) { if (status_) status_(message); }

void ActionsWorkspaceComponent::Notify(NotificationType type, const std::string& message) {
    Notify(message);
    if (notify_operation_) notify_operation_(type, message);
}
void ActionsWorkspaceComponent::OpenNameDialog(Dialog dialog, std::string value) {
    dialog_ = dialog;
    name_input_ = std::move(value);
    *name_selection_ = {};
    name_selection_->cursor = static_cast<int>(name_input_.size());
    name_component_->TakeFocus();
}
void ActionsWorkspaceComponent::CloseDialog() {
    dialog_ = Dialog::None;
    rename_action_target_.reset();
    rename_action_error_.clear();
    merge_source_id_.clear();
    merge_source_tabs_.clear();
    merge_selected_tabs_.clear();
    merge_tab_boxes_.clear();
    merge_tab_cursor_ = 0;
    TakeFocus();
}
void ActionsWorkspaceComponent::AfterMutation(const std::string& message) {
    NormalizeSelection(); if (groups_changed_) groups_changed_();
    Notify(NotificationType::Success, message);
    CloseDialog();
}

void ActionsWorkspaceComponent::NewGroup() {
    OpenNameDialog(Dialog::NewGroup);
}
void ActionsWorkspaceComponent::RenameGroup() {
    if (const auto* g = SelectedGroup()) OpenNameDialog(Dialog::RenameGroup, g->name);
}
void ActionsWorkspaceComponent::DeleteGroup() {
    const ActionGroup* group = SelectedGroup();
    if (!group) return;
    if (!CanDeleteGroup(*group)) {
        Notify("This group belongs to a registered project.");
        return;
    }
    if (group->project_id) {
        std::string error;
        if (!repository_.ConvertGroupToGeneral(selected_group_id_, error)) {
            Notify("Group update failed: " + error);
            return;
        }
        if (groups_changed_) groups_changed_();
    }
    dialog_ = Dialog::DeleteGroup;
}

bool ActionsWorkspaceComponent::CanDeleteGroup(const ActionGroup& group) const {
    return !group.project_id ||
        (is_missing_project_ && is_missing_project_(*group.project_id));
}
void ActionsWorkspaceComponent::MergeGroup() {
    const ActionGroup* selected = SelectedGroup();
    if (!selected) { Notify("No group selected."); return; }
    const auto& groups = repository_.Data().groups;
    const std::string base = BaseGroupName(selected->name);

    // Other groups sharing the same base name (e.g. "Foo" and "Foo (1)").
    std::vector<const ActionGroup*> candidates;
    for (const auto& g : groups) {
        if (g.id == selected->id) continue;
        if (BaseGroupName(g.name) == base) candidates.push_back(&g);
    }
    if (candidates.empty()) {
        Notify("No similar group to merge into.");
        return;
    }

    // The group to keep: prefer the one whose name matches the active project,
    // otherwise the non-numbered ("clean") name, otherwise the first candidate.
    const ActionGroup* target = nullptr;
    if (project_) {
        for (const auto& g : groups)
            if (BaseGroupName(g.name) == base && g.name == project_->second) {
                target = &g;
                break;
            }
    }
    if (!target) {
        for (const auto* c : candidates)
            if (!HasNumberedSuffix(c->name)) { target = c; break; }
    }
    if (!target) target = candidates.front();

    // The group merged away: the selected one, unless the selected one is the target.
    const ActionGroup* source = (selected->id == target->id) ? candidates.front() : selected;

    merge_target_id_ = target->id;
    dialog_ = Dialog::MergeGroup;
    name_component_->TakeFocus();
}
void ActionsWorkspaceComponent::NewPage() {
    if (SelectedGroup()) OpenNameDialog(Dialog::NewPage);
}
void ActionsWorkspaceComponent::RenamePage() {
    if (const auto* p = SelectedPage()) OpenNameDialog(Dialog::RenamePage, p->name);
}
void ActionsWorkspaceComponent::DeletePage() {
    if (SelectedPage()) dialog_ = Dialog::DeletePage;
}
void ActionsWorkspaceComponent::AddAction() {
    const ActionGroup* group = SelectedGroup();
    if (!group) {
        Notify("Select an Actions group before adding an action.");
        return;
    }
    if (!SelectedPage() && !group->pages.empty()) {
        Notify("Select an Actions page before adding an action.");
        return;
    }
    ConfigureEditorVariables();
    action_editor_modal_->Open();
}
void ActionsWorkspaceComponent::EditAction() {
    if (const auto* item = SelectedItem(); item && action_editor_modal_) {
        ConfigureEditorVariables();
        action_editor_modal_->Open(item);
    }
}

void ActionsWorkspaceComponent::ConfigureEditorVariables() {
    const ActionPage* page = SelectedPage();
    const ActionVariables variables = page ? page->variables : ActionVariables{};
    std::vector<std::string> names;
    for (const auto& variable : variables.definitions) names.push_back(variable.name);
    const auto* option = FindActionOption(variables, variables.active_option);
    action_editor_modal_->SetVariables(std::move(names), option ? option->name : "Default",
        [variables](std::string_view content, std::string& error) {
            return ActionVariableResolver(variables, variables.active_option).Resolve(content, error);
        });
}

bool ActionsWorkspaceComponent::HasOpenVariablesDialog() const {
    return variables_modal_->IsOpen() || dialog_ == Dialog::PickVariableOption;
}

void ActionsWorkspaceComponent::OpenVariables() {
    if (action_editor_modal_->IsOpen()) return;
    const auto* page = SelectedPage();
    if (!page) { Notify("Select an Actions page to edit variables."); return; }
    context_menu_.Close();
    variables_modal_->Open(page->variables,
        [this, group = selected_group_id_, id = page->id](const ActionVariables& variables, std::string& error) {
            if (!repository_.UpdatePageVariables(group, id, variables, error)) return false;
            ClearActionSearchHighlights();
            Notify(NotificationType::Success, "Saved page variables");
            return true;
        });
}

void ActionsWorkspaceComponent::ActivateVariableOption(std::string id) {
    const auto* page = SelectedPage();
    if (!page || page->variables.active_option == id) return;
    auto variables = page->variables;
    variables.active_option = std::move(id);
    const auto* option = FindActionOption(variables, variables.active_option);
    const std::string label = option ? option->name : "Default";
    std::string error;
    if (!repository_.UpdatePageVariables(selected_group_id_, selected_page_id_, std::move(variables), error)) {
        Notify(NotificationType::Error, error);
        return;
    }
    Notify(NotificationType::Success, "Active option: " + label);
}

void ActionsWorkspaceComponent::OpenVariableOptions() {
    const auto* page = SelectedPage();
    if (!page || page->variables.options.empty()) return;
    option_cursor_ = 0;
    for (size_t i = 0; i < page->variables.options.size(); ++i) {
        if (page->variables.options[i].id == page->variables.active_option) option_cursor_ = i + 1;
    }
    dialog_ = Dialog::PickVariableOption;
}
void ActionsWorkspaceComponent::DeleteAction() { if (SelectedItem()) dialog_ = Dialog::DeleteAction; }

void ActionsWorkspaceComponent::MovePage(int delta) {
    std::string error; if (!repository_.MovePage(selected_group_id_, selected_page_id_, delta, error)) Notify("Page move failed: " + error); else AfterMutation("Page moved");
}
void ActionsWorkspaceComponent::MoveAction(int delta) {
    std::string error;
    if (!repository_.MoveItem(selected_group_id_, selected_page_id_, selected_item_id_, delta, error)) {
        Notify("Action move failed: " + error);
        return;
    }
    if (const auto* page = SelectedPage()) {
        const int index = IndexById(page->items, selected_item_id_);
        if (index >= 0) {
            const size_t row = static_cast<size_t>(index);
            if (row < item_scroll_ || row >= item_scroll_ + items_visible_count_) {
                // Start at the moved item when the adjacent card is outside the
                // fully visible range. A partially visible card can be taller.
                item_scroll_ = row;
                items_visible_count_ = 1;
                item_boxes_.clear();
                item_box_ids_.clear();
            }
        }
    }
    AfterMutation("Action moved");
}
void ActionsWorkspaceComponent::MergeAction() {
    const ActionPage* page = SelectedPage();
    if (!page) { Notify("Select an Actions page first."); return; }
    const int target_index = IndexById(page->items, selected_item_id_);
    if (target_index < 0 || static_cast<size_t>(target_index + 1) >= page->items.size()) {
        Notify("There is no action below the selected action.");
        return;
    }
    const ActionItem& target = page->items[static_cast<size_t>(target_index)];
    const ActionItem& source = page->items[static_cast<size_t>(target_index + 1)];
    auto active = [](const ActionTab& tab) {
        return !tab.caption.empty() || !tab.content.empty() || tab.hide_text;
    };
    std::vector<size_t> source_tabs;
    for (size_t i = 0; i < source.tabs.size(); ++i)
        if (active(source.tabs[i])) source_tabs.push_back(i);
    if (source_tabs.empty()) {
        Notify("The action below has no active tabs to merge.");
        return;
    }
    const size_t active_target_tabs = static_cast<size_t>(std::count_if(
        target.tabs.begin(), target.tabs.end(), active));
    const size_t free_slots = kMaxActionTabs > active_target_tabs
        ? kMaxActionTabs - active_target_tabs : 0;
    if (free_slots == 0) {
        Notify("The selected action has no free tabs.");
        return;
    }
    merge_source_id_ = source.id;
    if (source_tabs.size() <= free_slots) {
        std::string error;
        if (repository_.MergeActionTabs(selected_group_id_, selected_page_id_,
                target.id, source.id, source_tabs, error)) {
            AfterMutation("Action merged");
        } else {
            Notify(error);
        }
        return;
    }
    merge_source_tabs_ = std::move(source_tabs);
    merge_selected_tabs_.assign(merge_source_tabs_.size(), false);
    for (size_t i = 0; i < free_slots; ++i) merge_selected_tabs_[i] = true;
    merge_tab_cursor_ = 0;
    dialog_ = Dialog::MergeAction;
}

void ActionsWorkspaceComponent::AcceptMergeAction() {
    const ActionPage* page = SelectedPage();
    const int target_index = page
        ? IndexById(page->items, selected_item_id_) : -1;
    if (!page || target_index < 0 ||
        static_cast<size_t>(target_index + 1) >= page->items.size() ||
        page->items[static_cast<size_t>(target_index + 1)].id != merge_source_id_) {
        Notify("The action to merge is no longer available.");
        CloseDialog();
        return;
    }
    std::vector<size_t> selected;
    for (size_t i = 0; i < merge_selected_tabs_.size(); ++i)
        if (merge_selected_tabs_[i]) selected.push_back(merge_source_tabs_[i]);
    if (selected.empty()) {
        Notify("Select at least one tab to merge.");
        return;
    }
    std::string error;
    if (repository_.MergeActionTabs(selected_group_id_, selected_page_id_,
            selected_item_id_, merge_source_id_, selected, error)) {
        merge_source_id_.clear();
        merge_source_tabs_.clear();
        merge_selected_tabs_.clear();
        merge_tab_boxes_.clear();
        AfterMutation("Action merged");
    } else {
        Notify(error);
    }
}

void ActionsWorkspaceComponent::ToggleMergeActionTab(size_t index) {
    if (index >= merge_selected_tabs_.size()) return;
    if (merge_selected_tabs_[index]) {
        merge_selected_tabs_[index] = false;
        return;
    }
    const ActionItem* target = SelectedItem();
    const size_t active_target_tabs = target ? static_cast<size_t>(
        std::count_if(target->tabs.begin(), target->tabs.end(),
            [](const ActionTab& tab) {
                return !tab.caption.empty() || !tab.content.empty() || tab.hide_text;
            })) : kMaxActionTabs;
    const size_t capacity = kMaxActionTabs > active_target_tabs
        ? kMaxActionTabs - active_target_tabs : 0;
    const size_t selected = static_cast<size_t>(std::count(
        merge_selected_tabs_.begin(), merge_selected_tabs_.end(), true));
    if (selected < capacity) merge_selected_tabs_[index] = true;
}

void ActionsWorkspaceComponent::CopySelectedAction(int tab_index) {
    const auto* page = SelectedPage();
    const ActionItem* item = SelectedItem();
    if (!page || !item) { Notify(NotificationType::Warning, "No action selected"); return; }
    if (item->tabs.empty()) { Notify(NotificationType::Warning, "Action has no content"); return; }
    const size_t index = std::min(static_cast<size_t>(std::max(0, tab_index)),
        item->tabs.size() - 1);
    CopyActionBlock(*page, *item, index);
}

ActionsWorkspaceComponent::CopyResult ActionsWorkspaceComponent::CopyActionBlock(
    const ActionPage& page, const ActionItem& item, size_t block) {
    if (block >= item.tabs.size()) return CopyResult::InvalidContent;
    ActionVariableResolver resolver(page.variables, page.variables.active_option);
    std::string error;
    auto text = resolver.Resolve(item.tabs[block].content, error);
    if (!text) { Notify(NotificationType::Error, error); return CopyResult::InvalidContent; }
    const bool copied = clipboard_ && clipboard_(*text);
    Notify(copied ? NotificationType::Success : NotificationType::Error,
        copied ? "Copied action: " + item.title
        : "Could not copy action to the system clipboard");
    return copied ? CopyResult::Copied : CopyResult::ClipboardFailure;
}

void ActionsWorkspaceComponent::FlashCopyCaption(const std::string& item_id, size_t block) {
    copy_caption_deadlines_[{item_id, block}] =
        std::chrono::steady_clock::now() + kCopyCaptionFlashDuration;
}

void ActionsWorkspaceComponent::CopyAllActions() {
    const ActionPage* page = SelectedPage();
    if (!page || page->items.empty()) {
        Notify(NotificationType::Warning, "No actions to copy");
        return;
    }
    std::string text;
    ActionVariableResolver resolver(page->variables, page->variables.active_option);
    bool first = true;
    for (const ActionItem& item : page->items) {
        for (const ActionTab& tab : item.tabs) {
            std::string error;
            auto resolved = resolver.Resolve(tab.content, error);
            if (!resolved) { Notify(NotificationType::Error, item.title + ": " + error); return; }
            if (!first) text += "\n\n";
            text += *resolved;
            first = false;
        }
    }
    const bool copied = clipboard_ && clipboard_(text);
    Notify(copied ? NotificationType::Success : NotificationType::Error,
        copied ? "Copied all actions" : "Could not copy actions to the system clipboard");
}

bool ActionsWorkspaceComponent::HasSelectedPage() const {
    return SelectedPage() != nullptr;
}

uint64_t ActionsWorkspaceComponent::Revision() const {
    const size_t group_hash = std::hash<std::string>{}(selected_group_id_);
    const size_t page_hash = std::hash<std::string>{}(selected_page_id_);
    const uint64_t scope = static_cast<uint64_t>(group_hash) ^
        (static_cast<uint64_t>(page_hash) + 0x9e3779b97f4a7c15ULL +
            (static_cast<uint64_t>(group_hash) << 6) +
            (static_cast<uint64_t>(group_hash) >> 2));
    return repository_.Revision() ^ scope;
}

std::vector<ActionsWorkspaceComponent::ActionSearchResult>
ActionsWorkspaceComponent::SearchActions(const std::string& query,
    bool match_case, bool whole_word, size_t limit) {
    action_search_matches_.clear();
    action_search_active_ = 0;
    std::vector<ActionSearchResult> results;
    const ActionPage* page = SelectedPage();
    if (!page || query.empty()) return results;

    const LiteralMatcher matcher(query, match_case, whole_word);
    auto scan = [&](const ActionItem& item, const std::string& text,
                    ActionField field, int tab_index,
                    const std::string& title_prefix) {
        for (const auto [start, length] : matcher.Find(text)) {
            ActionSearchResult match;
            match.item_id = item.id;
            match.field = field;
            match.tab_index = tab_index;
            match.byte = start;
            match.length = length;
            action_search_matches_.push_back(match);
            if (results.size() < limit) {
                match.label = title_prefix;
                if (field == ActionField::Content) {
                    const auto bounds = LineBounds(text, start);
                    match.preview = text.substr(
                        bounds.first, bounds.second - bounds.first);
                    match.preview_match_start = start - bounds.first;
                    match.preview_match_length = length;
                    if (tab_index >= 0 &&
                        static_cast<size_t>(tab_index) < item.tabs.size() &&
                        item.tabs[static_cast<size_t>(tab_index)].hide_text) {
                        match.preview = kHiddenContentMask;
                        match.preview_match_start = 0;
                        match.preview_match_length = 0;
                    }
                } else {
                    match.preview = text;
                    match.preview_match_start = start;
                    match.preview_match_length = length;
                }
                results.push_back(std::move(match));
            }
        }
    };

    for (const ActionItem& item : page->items) {
        const std::string short_title = LimitUtf8Characters(item.title, 12);
        const std::string prefix = short_title.empty() ? "Action" : short_title;
        scan(item, item.title, ActionField::Title, 0, prefix + " · title");
        for (size_t tab_index = 0; tab_index < item.tabs.size(); ++tab_index) {
            const ActionTab& tab = item.tabs[tab_index];
            const std::string tab_label = tab_index == 0
                ? std::string{} : " · tab " + std::to_string(tab_index + 1);
            scan(item, tab.caption, ActionField::Caption,
                static_cast<int>(tab_index), prefix + tab_label + " · caption");
            scan(item, tab.content, ActionField::Content,
                static_cast<int>(tab_index), prefix + tab_label + " · content");
        }
    }
    return results;
}

void ActionsWorkspaceComponent::ActivateActionSearchResult(size_t index) {
    const ActionPage* page = SelectedPage();
    if (!page || index >= action_search_matches_.size()) return;
    const ActionSearchResult& match = action_search_matches_[index];
    const int item_index = IndexById(page->items, match.item_id);
    if (item_index < 0) return;
    action_search_active_ = index;
    selected_item_id_ = match.item_id;
    previewed_item_id_.clear();
    const size_t target = static_cast<size_t>(item_index);
    const size_t visible = items_visible_count_ ? items_visible_count_ : 1;
    if (target < item_scroll_) {
        item_scroll_ = target;
    } else if (target >= item_scroll_ + visible) {
        item_scroll_ = target + 1 - visible;
    }
}

bool ActionsWorkspaceComponent::ReplaceActionSearchResult(size_t index,
    const std::string& replacement, std::string& error) {
    if (index >= action_search_matches_.size()) {
        error = "No match to replace";
        return false;
    }
    const ActionSearchResult match = action_search_matches_[index];
    ActionTextEdit edit;
    edit.item_id = match.item_id;
    edit.tab_index = match.tab_index;
    edit.field = match.field;
    edit.byte = match.byte;
    edit.length = match.length;
    edit.replacement = replacement;
    std::vector<ActionTextEdit> edits = {std::move(edit)};
    if (!repository_.ApplyTextEdits(selected_group_id_, selected_page_id_,
            std::move(edits), error)) {
        return false;
    }
    NormalizeSelection();
    action_search_matches_.clear();
    action_search_active_ = 0;
    if (groups_changed_) groups_changed_();
    Notify("Replaced action text");
    return true;
}

bool ActionsWorkspaceComponent::ReplaceAllActionsText(
    const std::string& replacement, std::string& error) {
    if (action_search_matches_.empty()) return true;
    std::vector<ActionTextEdit> edits;
    edits.reserve(action_search_matches_.size());
    for (const ActionSearchResult& match : action_search_matches_) {
        ActionTextEdit edit;
        edit.item_id = match.item_id;
        edit.tab_index = match.tab_index;
        edit.field = match.field;
        edit.byte = match.byte;
        edit.length = match.length;
        edit.replacement = replacement;
        edits.push_back(std::move(edit));
    }
    const size_t applied = edits.size();
    if (!repository_.ApplyTextEdits(selected_group_id_, selected_page_id_,
            std::move(edits), error)) {
        return false;
    }
    NormalizeSelection();
    action_search_matches_.clear();
    action_search_active_ = 0;
    if (groups_changed_) groups_changed_();
    Notify("Replaced " + std::to_string(applied) + " action matches");
    return true;
}

void ActionsWorkspaceComponent::ClearActionSearchHighlights() {
    action_search_matches_.clear();
    action_search_active_ = 0;
}

bool ActionsWorkspaceComponent::ImportActions(
    std::vector<ActionItem> items, std::string& error) {
    return ImportActionsTo(std::move(items), selected_group_id_, selected_page_id_, error);
}

bool ActionsWorkspaceComponent::ImportActionsTo(std::vector<ActionItem> items,
    const std::string& group_id, const std::string& page_id, std::string& error) {
    const size_t count = items.size();
    if (!repository_.AppendItems(group_id, page_id, std::move(items), error)) return false;
    selected_group_id_ = group_id;
    selected_page_id_ = page_id;
    NormalizeSelection();
    const ActionPage* page = SelectedPage();
    if (page && page->items.size() >= count) {
        selected_item_id_ = page->items[page->items.size() - count].id;
    }
    item_scroll_ = page && page->items.size() > count
        ? page->items.size() - count
        : 0;
    if (groups_changed_) groups_changed_();
    Notify("Imported " + std::to_string(count) +
        (count == 1 ? " action" : " actions"));
    return true;
}

void ActionsWorkspaceComponent::AcceptDialog() {
    std::string id, error;
    switch (dialog_) {
        case Dialog::NewGroup:
            if (repository_.CreateGroup(name_input_, id, error)) { selected_group_id_ = id; AfterMutation("Group created"); } break;
        case Dialog::RenameGroup:
            if (repository_.RenameGroup(selected_group_id_, name_input_, error)) AfterMutation("Group renamed"); break;
        case Dialog::NewPage:
            if (repository_.CreatePage(selected_group_id_, name_input_, id, error)) { selected_page_id_ = id; AfterMutation("Page created"); } break;
        case Dialog::RenamePage:
            if (repository_.RenamePage(selected_group_id_, selected_page_id_, name_input_, error)) AfterMutation("Page renamed"); break;
        case Dialog::RenameAction: {
            if (!rename_action_target_) return;
            const auto& target = *rename_action_target_;
            if (repository_.RenameItem(target.group_id, target.page_id, target.item_id, name_input_, rename_action_error_)) {
                AfterMutation("Action renamed");
            } else {
                Notify(rename_action_error_);
            }
            return;
        }
        case Dialog::DeleteGroup:
            if (repository_.DeleteGroup(selected_group_id_, error)) { selected_group_id_.clear(); AfterMutation("Group deleted"); } break;
        case Dialog::MergeGroup:
            if (repository_.MergeGroups(selected_group_id_, merge_target_id_, error)) {
                merge_target_id_.clear();
                AfterMutation("Groups merged");
            }
            break;
        case Dialog::MergeAction:
            AcceptMergeAction();
            return;
        case Dialog::DeletePage: {
            const bool permanent = SelectedGroup() && SelectedGroup()->trash;
            if (repository_.SoftDeletePage(selected_group_id_, selected_page_id_, error)) {
                selected_page_id_.clear();
                AfterMutation(permanent ? "Page deleted permanently" : "Page moved to Deleted");
            }
            break;
        }
        case Dialog::DeleteAction:
            if (repository_.DeleteItem(selected_group_id_, selected_page_id_, selected_item_id_, error)) { selected_item_id_.clear(); AfterMutation("Action deleted"); } break;
        case Dialog::PickVariableOption:
        case Dialog::None: return;
    }
    if (!error.empty()) Notify(error);
}

ftxui::Element ActionsWorkspaceComponent::RenderItems() {
    using namespace ftxui; const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto now = std::chrono::steady_clock::now();
    for (auto entry = copy_caption_deadlines_.begin(); entry != copy_caption_deadlines_.end();) {
        if (entry->second <= now) entry = copy_caption_deadlines_.erase(entry);
        else ++entry;
    }
    if (!copy_caption_deadlines_.empty()) animation::RequestAnimationFrame();

    const ActionPage* page = SelectedPage();
    const bool page_changed = selected_page_id_ != items_layout_page_id_;
    if (page_changed) {
        items_layout_page_id_ = selected_page_id_;
        // Use a conservative first-frame estimate so a newly selected page is
        // scrollable before its variable-height cards have been laid out.
        items_visible_count_ = page && !page->items.empty() ? 1 : 0;
    }
    if (items_view_box_.x_max > items_view_box_.x_min ||
        items_view_box_.y_max > items_view_box_.y_min) {
        items_view_known_ = true;
    }
    size_t visible_rows = 0;
    if (items_view_known_) {
        visible_rows = static_cast<size_t>(
            std::max(0, items_view_box_.y_max - items_view_box_.y_min + 1));
        if (!page_changed) UpdateItemsVisibleCountFromLayout();
    }
    items_visible_rows_ = visible_rows;

    Elements cards; item_boxes_.clear(); item_box_ids_.clear(); copy_boxes_.clear();
    auto header_rows = std::make_shared<std::vector<int>>();
    std::string header = page ? page->name : "Actions";
    const size_t total_items = page ? page->items.size() : 0;
    const size_t visible_items = items_visible_count_ ? items_visible_count_ : total_items;
    const size_t max_scroll = total_items > visible_items ? total_items - visible_items : 0;
    if (item_scroll_ > max_scroll) item_scroll_ = max_scroll;
    if (!page) cards.push_back(text(" No page selected") | dim | color(theme.foreground));
    else if (page->items.empty()) cards.push_back(text(" No actions on this page") | dim | color(theme.foreground));
    else {
        const int selected = IndexById(page->items, selected_item_id_);
        const size_t start = std::min(item_scroll_, page->items.size() - 1);
        // Same stable-address requirement for reflect() as in RenderPages.
        item_boxes_.assign(page->items.size() - start, {});
        item_box_ids_.reserve(item_boxes_.size());
        copy_boxes_.assign(page->items.size() - start, {});
        header_rows = std::make_shared<std::vector<int>>(
            page->items.size() - start, -1);
        for (size_t i = start; i < page->items.size(); ++i) {
            const auto& item = page->items[i];
            item_box_ids_.push_back(item.id);
            const bool is_selected = static_cast<int>(i) == selected;
            const std::string title = LimitActionMetadata(item.title);
            const ActionSearchResult* active_match =
                action_search_active_ < action_search_matches_.size() &&
                action_search_matches_[action_search_active_].item_id == item.id
                    ? &action_search_matches_[action_search_active_] : nullptr;
            Elements action_buttons;
            for (size_t tab_index = 0; tab_index < item.tabs.size() &&
                 tab_index < kMaxActionTabs; ++tab_index) {
                if (tab_index > 0 && item.tabs[tab_index].caption.empty() &&
                    item.tabs[tab_index].content.empty() &&
                    !item.tabs[tab_index].hide_text) continue;
                const std::string button_caption = item.tabs[tab_index].caption.empty()
                    ? (tab_index == 0 ? "Copy" : "Copy " + std::to_string(tab_index + 1))
                    : LimitActionCaption(item.tabs[tab_index].caption);
                const bool flashing = !copy_caption_deadlines_.empty() &&
                    copy_caption_deadlines_.count({item.id, tab_index}) != 0;
                ButtonSpec copy_spec = ButtonSpecFromLabel(
                    button_caption, flashing ? ButtonRole::Primary : ButtonRole::Secondary,
                    ButtonVariant::Minimal, ButtonSize::Compact);
                Element button = RenderButton(theme, copy_spec);
                if (active_match && active_match->field == ActionField::Caption &&
                    active_match->tab_index == static_cast<int>(tab_index)) {
                    const size_t begin = active_match->byte;
                    const size_t end = std::min(button_caption.size(),
                        begin + active_match->length);
                    if (begin < end) {
                        const ButtonStyle style = ResolveButtonStyle(
                            theme, copy_spec.role, ButtonState::Normal);
                        const auto match_flash_color = style.accent == theme.active_match_bg
                            ? theme.button_utility : style.accent;
                        Elements parts = {text(" ")};
                        if (begin > 0) parts.push_back(text(button_caption.substr(0, begin)) |
                            color(style.accent));
                        parts.push_back(text(button_caption.substr(begin, end - begin)) |
                            bgcolor(theme.active_match_bg) |
                            color(flashing ? match_flash_color : theme.selection_fg));
                        if (end < button_caption.size())
                            parts.push_back(text(button_caption.substr(end)) | color(style.accent));
                        parts.push_back(text(" "));
                        button = hbox(std::move(parts));
                    }
                }
                Element button_slot = hbox({filler(), std::move(button), filler()}) |
                    size(WIDTH, EQUAL, 14);
                action_buttons.push_back(std::move(button_slot) |
                    reflect(copy_boxes_[i - start][tab_index]) | notflex);
            }
            const size_t preview_tab = previewed_item_id_ == item.id &&
                previewed_tab_index_ < item.tabs.size()
                    ? previewed_tab_index_
                : active_match &&
                active_match->field == ActionField::Content &&
                active_match->tab_index >= 0 &&
                static_cast<size_t>(active_match->tab_index) < item.tabs.size()
                    ? static_cast<size_t>(active_match->tab_index) : 0;
            const ActionTab empty_tab{};
            const ActionTab& tab = item.tabs.empty() ? empty_tab : item.tabs[preview_tab];
            const bool highlighted_content = active_match &&
                active_match->field == ActionField::Content &&
                static_cast<size_t>(std::max(0, active_match->tab_index)) == preview_tab;
            const std::string title_preview = LimitUtf8Characters(
                title, kActionMetadataFirstRowCharacters);
            Element title_row = hbox({
                    RenderHighlightedLine(theme, title_preview, 0,
                        active_match && active_match->field == ActionField::Title
                            ? active_match->byte : 0,
                        active_match && active_match->field == ActionField::Title
                            ? active_match->length : 0) | bold | xflex,
                    filler(),
                }) |
                bgcolor(theme.modal_selected_item_bg) |
                color(theme.modal_selected_item_fg) |
                xflex;
            Element buttons_row = hbox({
                filler(), hflow(std::move(action_buttons)), text(" "),
            }) | xflex;
            Elements body = {
                std::move(title_row), text(""), std::move(buttons_row), text(""),
            };
            if (highlighted_content && !tab.hide_text) {
                const auto bounds = LineBounds(tab.content, active_match->byte);
                const std::string line = tab.content.substr(
                    bounds.first, bounds.second - bounds.first);
                body.push_back(hbox({
                    text("     "),
                    RenderHighlightedLine(theme, line, 0,
                        active_match->byte - bounds.first,
                        active_match->length) | xflex,
                }));
            }
            Element content = tab.hide_text
                ? hbox({text("     "), text(kHiddenContentMask) |
                    color(is_selected ? theme.modal_accent : theme.foreground)})
                : hbox({text("     "),
                    paragraph(tab.content) |
                        color(is_selected ? theme.modal_accent : theme.foreground) |
                        yframe |
                        size(HEIGHT, LESS_THAN, kActionContentPreviewRows) | xflex}) |
                    yframe |
                    size(HEIGHT, LESS_THAN, kActionContentPreviewRows);
            body.push_back(std::move(content));
            Element card_content = vbox(std::move(body)) | xflex;
            Element card = WithActionEndMarker(
                std::move(card_content), is_selected, theme.button_success,
                theme.modal_selected_item_bg, header_rows, i - start) |
                xflex | reflect(item_boxes_[i - start]);
            cards.push_back(card);
            if (i + 1 < page->items.size()) cards.push_back(text(""));
        }
    }
    Element title_row = hbox({
        text(header) | bold | color(theme.foreground) | xflex,
        text("          "),
        hbox({
            separator() | color(BorderColor(theme)),
            text(" Add Action ") | color(theme.foreground),
        }) | reflect(add_action_box_),
    });
    Element list = hbox({
        vbox(std::move(cards)) | yframe | xflex,
        ExtendHeaderBackground(RenderItemsScrollbar(
            visible_rows, total_items, visible_items, item_scroll_, max_scroll,
            theme, header_rows), header_rows, theme.modal_selected_item_bg),
    }) | yflex | reflect(items_view_box_);
    return vbox({title_row, page ? RenderVariableToolbar(*page, theme) : text(""), list}) |
        reflect(items_box_) | xflex;
}

ftxui::Element ActionsWorkspaceComponent::RenderVariableToolbar(const ActionPage& page, const Theme& theme) {
    using namespace ftxui;
    auto button = [](std::string label, bool selected = false) {
        auto spec = ButtonSpecFromLabel(std::move(label), ButtonRole::Utility,
            ButtonVariant::Bracket, ButtonSize::Compact);
        spec.selected = selected;
        return spec;
    };
    auto width = [](const ButtonSpec& spec) {
        return string_width(PadButtonCaption(ButtonCaptionText(spec), spec.size)) + 2;
    };
    const auto variables = button("Variables");
    const auto more = button("More");
    const auto& settings = page.variables;
    std::vector<std::pair<std::string, ButtonSpec>> options;
    auto add = [&](std::string id, const std::string& name) {
        const bool selected = settings.active_option == id;
        options.emplace_back(std::move(id), button(selected ? "✓ " + name : name, selected));
    };
    if (settings.enabled || !settings.definitions.empty() || !settings.options.empty()) {
        add(kDefaultActionOption, "Default");
        for (const auto& option : settings.options) add(option.id, option.name);
    }

    int available = items_box_.x_max > items_box_.x_min
        ? items_box_.x_max - items_box_.x_min + 1 : Terminal::Size().dimx;
    available -= width(variables) + 1;
    int required = 0;
    for (const auto& option : options) required += width(option.second) + 1;
    const bool overflow = required > available && options.size() > 1;
    if (overflow) available -= width(more) + 1;
    for (const auto& option : options) {
        if (option.second.selected) available -= width(option.second) + 1;
    }

    variables_box_ = {1, 0, 1, 0};
    more_options_box_ = {1, 0, 1, 0};
    option_boxes_.clear();
    option_boxes_.reserve(options.size());
    Elements toolbar = {RenderButton(theme, variables) | reflect(variables_box_)};
    for (auto& option : options) {
        const int columns = width(option.second) + 1;
        if (!option.second.selected && columns > available) continue;
        if (!option.second.selected) available -= columns;
        option_boxes_.emplace_back(std::move(option.first), Box{});
        toolbar.push_back(text(" "));
        toolbar.push_back(RenderButton(theme, option.second) | reflect(option_boxes_.back().second));
    }
    if (overflow) {
        toolbar.push_back(text(" "));
        toolbar.push_back(RenderButton(theme, more) | reflect(more_options_box_));
    }
    toolbar.push_back(filler());
    return hbox(std::move(toolbar));
}

bool ActionsWorkspaceComponent::HandleVariableOptionsEvent(ftxui::Event event) {
    using namespace ftxui;
    const auto* page = SelectedPage();
    if (!page || event == Event::Escape) { CloseDialog(); return true; }
    const size_t options = page->variables.options.size() + 1;
    if (event == Event::ArrowDown) option_cursor_ = (option_cursor_ + 1) % options;
    if (event == Event::ArrowUp) option_cursor_ = (option_cursor_ + options - 1) % options;
    bool activate = event == Event::Return;
    if (event.is_mouse()) {
        const auto& mouse = event.mouse();
        if (mouse.button == Mouse::Left && mouse.motion == Mouse::Pressed) {
            for (size_t i = 0; i < option_dialog_boxes_.size(); ++i) {
                if (!option_dialog_boxes_[i].Contain(mouse.x, mouse.y)) continue;
                option_cursor_ = i;
                activate = true;
                break;
            }
        }
    }
    if (activate && option_cursor_ < options) {
        ActivateVariableOption(option_cursor_ == 0 ? kDefaultActionOption
            : page->variables.options[option_cursor_ - 1].id);
        CloseDialog();
    }
    return true;
}

void ActionsWorkspaceComponent::UpdateItemsVisibleCountFromLayout() {
    if (!items_view_known_) return;
    size_t visible_count = 0;
    for (const auto& box : item_boxes_) {
        if (box.IsEmpty()) continue;
        if (box.y_max < items_view_box_.y_min) continue;
        if (box.y_min > items_view_box_.y_max) break;
        // reflect() clips a partially visible card to the viewport. A card
        // touching the lower boundary may therefore have additional rows
        // below the screen, so do not count it as fully visible.
        if (box.y_max >= items_view_box_.y_max) break;
        ++visible_count;
    }
    if (visible_count > 0) {
        items_visible_count_ = visible_count;
    }
}

ftxui::Element ActionsWorkspaceComponent::RenderItemsScrollbar(
    size_t visible_rows, size_t total_items, size_t visible_items, size_t scroll,
    size_t max_scroll, const Theme& theme,
    const std::shared_ptr<std::vector<int>>& header_rows) {
    using namespace ftxui;
    if (visible_rows == 0) return emptyElement();
    const ScrollThumb thumb = ComputeScrollThumb(
        visible_rows, visible_items, total_items, scroll, max_scroll);
    Elements cells;
    cells.reserve(visible_rows);
    for (size_t row = 0; row < visible_rows; ++row) {
        if (!thumb.needed) {
            cells.push_back(text(std::string(kItemsScrollbarColumns, ' ')) |
                bgcolor(theme.background));
        } else if (row >= thumb.thumb_top && row < thumb.thumb_top + thumb.thumb_height) {
            cells.push_back(text(std::string(kItemsScrollbarColumns, ' ')) |
                bgcolor(theme.modal_selected_item_bg) |
                color(theme.modal_selected_item_fg));
        } else {
            cells.push_back(text("│ ") | color(theme.gutter) | dim);
        }
    }
    return vbox(std::move(cells)) | reflect(items_scrollbar_box_);
}

void ActionsWorkspaceComponent::ScrollItems(int delta) {
    const ActionPage* page = SelectedPage();
    if (!page || page->items.empty()) return;
    const size_t total_items = page->items.size();
    const size_t visible_items = items_visible_count_ ? items_visible_count_ : total_items;
    const size_t max_scroll = total_items > visible_items ? total_items - visible_items : 0;
    const long long target = static_cast<long long>(item_scroll_) + delta;
    item_scroll_ = static_cast<size_t>(
        std::clamp<long long>(target, 0, static_cast<long long>(max_scroll)));
}

ftxui::Element ActionsWorkspaceComponent::RenderDialog() {
    using namespace ftxui; const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (dialog_ == Dialog::None) return emptyElement();
    const bool confirm = dialog_ == Dialog::DeleteGroup || dialog_ == Dialog::DeletePage || dialog_ == Dialog::DeleteAction;
    Element body;
    if (dialog_ == Dialog::PickVariableOption) {
        Elements rows = {text(" Active option ") | bold, separator()};
        if (const auto* page = SelectedPage()) {
            const auto& variables = page->variables;
            option_dialog_boxes_.assign(variables.options.size() + 1, {});
            for (size_t i = 0; i < option_dialog_boxes_.size(); ++i) {
                const std::string id = i == 0 ? kDefaultActionOption : variables.options[i - 1].id;
                const std::string label = i == 0 ? "Default" : variables.options[i - 1].name;
                auto row = text((id == variables.active_option ? " ✓ " : "   ") + label + " ");
                if (i == option_cursor_) row |= bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg);
                rows.push_back(row | reflect(option_dialog_boxes_[i]));
            }
        }
        body = vbox(std::move(rows));
    } else if (confirm) {
        std::string question = " Confirm deletion? ";
        if (dialog_ == Dialog::DeletePage) {
            const ActionGroup* group = SelectedGroup();
            question = group && group->trash ? " Delete permanently? " : " Move page to Deleted? ";
        }
        body = vbox({text(question) | bold | color(theme.modal_text_color),
            text(" Enter: delete   Esc: cancel ") | color(theme.modal_text_color)});
    }
    else if (dialog_ == Dialog::MergeAction) {
        const ActionPage* page = SelectedPage();
        const int target_index = page
            ? IndexById(page->items, selected_item_id_) : -1;
        const ActionItem* source = page && target_index >= 0 &&
            static_cast<size_t>(target_index + 1) < page->items.size()
                ? &page->items[static_cast<size_t>(target_index + 1)] : nullptr;
        Elements rows = {
            text(" Not enough free tabs. Choose tabs to merge: ") |
                bold | color(theme.modal_text_color),
        };
        merge_tab_boxes_.assign(merge_source_tabs_.size(), {});
        for (size_t i = 0; i < merge_source_tabs_.size(); ++i) {
            const size_t tab_index = merge_source_tabs_[i];
            const ActionTab& tab = source && tab_index < source->tabs.size()
                ? source->tabs[tab_index] : ActionTab{};
            std::string label = tab.caption.empty()
                ? "Tab " + std::to_string(tab_index + 1) : tab.caption;
            const std::string marker = merge_selected_tabs_[i] ? "[x] " : "[ ] ";
            Element row = text(" " + marker + label);
            if (i == merge_tab_cursor_)
                row = row | bgcolor(theme.modal_selected_item_bg) |
                    color(theme.modal_selected_item_fg);
            else
                row = row | color(theme.modal_text_color);
            rows.push_back(std::move(row) | reflect(merge_tab_boxes_[i]));
        }
        rows.push_back(text(" Checked tabs move; unchecked tabs stay in the next action. ") |
            color(theme.modal_text_color));
        rows.push_back(text(" Arrows: move   Space/click: toggle   Enter: merge   Esc: cancel ") |
            dim | color(theme.modal_text_color));
        body = vbox(std::move(rows));
    }
    else if (dialog_ == Dialog::MergeGroup) {
        const ActionGroup* source = SelectedGroup();
        const ActionGroup* target = nullptr;
        for (const auto& g : repository_.Data().groups)
            if (g.id == merge_target_id_) { target = &g; break; }
        body = vbox({
            text(" Merge '" + (source ? source->name : std::string{}) + "' into '" +
                (target ? target->name : std::string{}) + "'? ") |
                bold | color(theme.modal_text_color),
            text(" Pages with duplicate names are renumbered (1), (2), ... ") |
                color(theme.modal_text_color),
            text(" The source group is removed.") | color(theme.modal_text_color),
            text(" Enter: merge   Esc: cancel ") | dim | color(theme.modal_text_color),
        });
    }
    else if (dialog_ == Dialog::RenameAction) {
        Elements rows = {
            text(" Rename Action ") | bold | color(theme.modal_text_color),
            name_component_->Render(),
            text(" Enter: save   Esc: cancel ") | dim | color(theme.modal_text_color),
        };
        if (!rename_action_error_.empty()) {
            rows.push_back(paragraph(rename_action_error_) | color(theme.button_warning));
        }
        body = vbox(std::move(rows));
    }
    else body = vbox({text(" Name ") | bold | color(theme.modal_text_color), name_component_->Render(),
        text(" Enter: save   Esc: cancel ") | dim | color(theme.modal_text_color)});
    return body | size(WIDTH, GREATER_THAN, 48) | borderStyled(ftxui::LIGHT, BorderColor(theme)) | bgcolor(theme.menu_background) | clear_under | center;
}

ftxui::Element ActionsWorkspaceComponent::OnRender() {
    using namespace ftxui; Element base = RenderItems() | flex;
    if (variables_modal_->IsOpen()) {
        if (items_box_.x_max > items_box_.x_min) {
            variables_modal_->SetAvailableWidth(items_box_.x_max - items_box_.x_min + 1);
        }
        return dbox({base, variables_modal_->View()->Render() | clear_under | center});
    }
    if (action_editor_modal_ && action_editor_modal_->IsOpen())
        return dbox({base, action_editor_modal_->View()->Render() | clear_under | center});
    if (dialog_ != Dialog::None) return dbox({base, RenderDialog()});
    return context_menu_.IsOpen() ? context_menu_.Overlay(std::move(base)) | flex : base;
}

ftxui::Component ActionsWorkspaceComponent::ActiveChild() {
    if (variables_modal_->IsOpen()) return variables_modal_->View();
    if (action_editor_modal_ && action_editor_modal_->IsOpen())
        return action_editor_modal_->View();
    if (dialog_ != Dialog::None) return (dialog_ == Dialog::MergeAction || dialog_ == Dialog::PickVariableOption)
        ? nullptr : name_component_;
    return nullptr;
}

ActionsContextMenu::Result ActionsWorkspaceComponent::ExecuteContextCommand(
    const ActionsContextMenu::Target& target, ActionsContextMenu::Command command, size_t block) {
    using Command = ActionsContextMenu::Command;
    using Result = ActionsContextMenu::Result;
    const auto& groups = repository_.Data().groups;
    const int group = IndexById(groups, target.group_id);
    if (group < 0) { Notify("Action is no longer available"); return Result::Close; }
    const auto& pages = groups[group].pages;
    const int page = IndexById(pages, target.page_id);
    if (page < 0) { Notify("Action is no longer available"); return Result::Close; }
    if (command == Command::Paste) {
        if (!read_clipboard_ || groups[group].trash) return Result::Close;
        read_clipboard_([this, target](std::optional<std::string> text) {
            if (!text || text->empty()) {
                Notify(NotificationType::Warning, "Clipboard has no text");
                return;
            }
            auto action = DecodeActionSnapshot(*text);
            if (!action) {
                Notify(NotificationType::Warning, "Clipboard does not contain a valid action item");
                return;
            }
            std::string id, error;
            if (!repository_.CreateItem(target.group_id, target.page_id, std::move(*action), id, error,
                    nullptr, target.item_id)) {
                Notify(NotificationType::Error, error);
                return;
            }
            selected_group_id_ = target.group_id;
            selected_page_id_ = target.page_id;
            selected_item_id_ = std::move(id);
            const size_t row = static_cast<size_t>(IndexById(SelectedPage()->items, selected_item_id_));
            const size_t visible = std::max<size_t>(1, items_visible_count_);
            if (row < item_scroll_) item_scroll_ = row;
            else if (row - item_scroll_ >= visible) item_scroll_ = row + 1 - visible;
            if (groups_changed_) groups_changed_();
            Notify(NotificationType::Success, "Added a new action from the clipboard");
        });
        return Result::Close;
    }
    const auto& items = pages[page].items;
    const int index = IndexById(items, target.item_id);
    if (index < 0) { Notify("Action is no longer available"); return Result::Close; }
    const auto& item = items[index];
    if (command == Command::CopyBlock) {
        const auto result = CopyActionBlock(pages[page], item, block);
        if (result == CopyResult::ClipboardFailure) return Result::ClipboardFailure;
        if (result == CopyResult::Copied) FlashCopyCaption(target.item_id, block);
        return Result::Close;
    }

    if (command == Command::CopyForConnect) {
        std::string snapshot;
        try {
            snapshot = EncodeActionSnapshot(item);
        } catch (const std::exception& error) {
            Notify(NotificationType::Error, error.what());
            return Result::Close;
        }
        if (!clipboard_ || !clipboard_(snapshot)) {
            Notify(NotificationType::Error, "Could not copy action to the system clipboard");
            return Result::ClipboardFailure;
        }
        Notify(NotificationType::Success, "Copied action JSON for Connect");
        return Result::Close;
    }

    if (selected_page_id_ != target.page_id) item_scroll_ = static_cast<size_t>(index);
    selected_group_id_ = target.group_id;
    selected_page_id_ = target.page_id;
    selected_item_id_ = target.item_id;
    if (command == Command::Edit) {
        EditAction();
    } else if (command == Command::Rename) {
        rename_action_target_ = target;
        rename_action_error_.clear();
        OpenNameDialog(Dialog::RenameAction, item.title);
    } else if (command == Command::MoveUp && index > 0) {
        MoveAction(-1);
    } else if (command == Command::MoveDown && static_cast<size_t>(index) + 1 < items.size()) {
        MoveAction(1);
    } else if (command == Command::MergeAction &&
        static_cast<size_t>(index) + 1 < items.size()) {
        MergeAction();
    }
    return Result::Close;
}

bool ActionsWorkspaceComponent::HandleContextMenuEvent(ftxui::Event event) {
    if (dialog_ != Dialog::None || variables_modal_->IsOpen() ||
        (action_editor_modal_ && action_editor_modal_->IsOpen())) return false;
    if (context_menu_.IsOpen()) {
        return context_menu_.OnEvent(std::move(event),
            [this](const ActionsContextMenu::Target& target, ActionsContextMenu::Command command, size_t block) {
                return ExecuteContextCommand(target, command, block);
            });
    }
    if (!event.is_mouse()) return false;
    const auto& mouse = event.mouse();
    if (mouse.button != ftxui::Mouse::Right || mouse.motion != ftxui::Mouse::Pressed ||
        !items_view_box_.Contain(mouse.x, mouse.y) ||
        items_scrollbar_box_.Contain(mouse.x, mouse.y)) return false;
    const auto* page = SelectedPage();
    if (!page || page->id != items_layout_page_id_) return false;

    const auto* group = SelectedGroup();
    const bool can_paste = read_clipboard_ && group && !group->trash;
    if (page->items.empty() && can_paste) {
        TakeFocus();
        context_menu_.Open(mouse.x, mouse.y, {selected_group_id_, page->id, {}},
            nullptr, false, false, false, true);
        return true;
    }

    for (size_t row = 0; row < item_boxes_.size(); ++row) {
        if (!item_boxes_[row].Contain(mouse.x, mouse.y)) continue;
        const int index = IndexById(page->items, item_box_ids_[row]);
        if (index < 0) return false;
        const auto& item = page->items[index];
        selected_item_id_ = item.id;
        items_scrollbar_dragging_ = false;
        TakeFocus();
        context_menu_.Open(mouse.x, mouse.y, {selected_group_id_, page->id, item.id},
            &item, index > 0, static_cast<size_t>(index) + 1 < page->items.size(),
            static_cast<size_t>(index) + 1 < page->items.size(), can_paste);
        return true;
    }
    return false;
}

bool ActionsWorkspaceComponent::OnEvent(ftxui::Event event) {
    if (variables_modal_->IsOpen()) return variables_modal_->OnEvent(std::move(event));
    if (dialog_ == Dialog::PickVariableOption) return HandleVariableOptionsEvent(std::move(event));
    if (action_editor_modal_ && action_editor_modal_->IsOpen())
        return action_editor_modal_->OnEvent(std::move(event));
    if (dialog_ != Dialog::None) {
        if (event == ftxui::Event::Escape) { CloseDialog(); return true; }
        if (dialog_ == Dialog::MergeAction) {
            if (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown) {
                const int delta = event == ftxui::Event::ArrowDown ? 1 : -1;
                const long long count = static_cast<long long>(merge_source_tabs_.size());
                merge_tab_cursor_ = static_cast<size_t>(
                    (static_cast<long long>(merge_tab_cursor_) + delta + count) % count);
                return true;
            }
            if (event == ftxui::Event::Character(" ")) {
                ToggleMergeActionTab(merge_tab_cursor_);
                return true;
            }
            if (event.is_mouse()) {
                const ftxui::Mouse mouse = event.mouse();
                if (mouse.button == ftxui::Mouse::Left &&
                    mouse.motion == ftxui::Mouse::Pressed) {
                    for (size_t i = 0; i < merge_tab_boxes_.size(); ++i) {
                        if (!merge_tab_boxes_[i].Contain(mouse.x, mouse.y)) continue;
                        merge_tab_cursor_ = i;
                        ToggleMergeActionTab(i);
                        return true;
                    }
                }
            }
            if (event == ftxui::Event::Return) { AcceptMergeAction(); return true; }
            return true;
        }
        if (event == ftxui::Event::Return) { AcceptDialog(); return true; }
        return name_component_->OnEvent(event);
    }
    if (HandleContextMenuEvent(event)) return true;
    const ActionPage* page = SelectedPage();
    if (page && event == ftxui::Event::Special("\x1bv")) { OpenVariables(); return true; }
    if (page && event == ftxui::Event::Special("\x1bo")) { OpenVariableOptions(); return true; }
    if (event == ftxui::Event::ArrowDown || event == ftxui::Event::ArrowUp) {
        if (page && !page->items.empty()) {
            const int delta = event == ftxui::Event::ArrowDown ? 1 : -1;
            int index = std::max(0, IndexById(page->items, selected_item_id_));
            index = std::clamp(index + delta, 0,
                static_cast<int>(page->items.size()) - 1);
            selected_item_id_ = page->items[static_cast<size_t>(index)].id;
            const size_t selected_index = static_cast<size_t>(index);
            if (selected_index < item_scroll_) item_scroll_ = selected_index;
            else if (items_visible_count_ > 0 &&
                     selected_index >= item_scroll_ + items_visible_count_)
                item_scroll_ = selected_index - items_visible_count_ + 1;
        }
        return true;
    }
    if (event == ftxui::Event::Return) { CopySelectedAction(); return true; }
    if (event.is_mouse()) {
        const ftxui::Mouse mouse = event.mouse();
        UpdateItemsVisibleCountFromLayout();
        const size_t total_items = page ? page->items.size() : 0;
        const size_t visible_items = items_visible_count_ ? items_visible_count_ : total_items;
        const size_t max_scroll = total_items > visible_items ? total_items - visible_items : 0;
        if (mouse.button == ftxui::Mouse::WheelUp && items_view_box_.Contain(mouse.x, mouse.y)) {
            ScrollItems(-kMouseWheelScrollItems);
            return true;
        }
        if (mouse.button == ftxui::Mouse::WheelDown && items_view_box_.Contain(mouse.x, mouse.y)) {
            ScrollItems(kMouseWheelScrollItems);
            return true;
        }
        if (items_scrollbar_dragging_ && mouse.motion == ftxui::Mouse::Released) {
            items_scrollbar_dragging_ = false;
            return true;
        }
        if (items_scrollbar_dragging_ && mouse.motion == ftxui::Mouse::Moved) {
            if (total_items > visible_items && items_visible_rows_ > 0) {
                const ScrollThumb thumb = ComputeScrollThumb(
                    items_visible_rows_, visible_items, total_items, 0, 0);
                if (thumb.track_space > 0) {
                    const long long delta = static_cast<long long>(mouse.y - items_scrollbar_drag_y_) *
                        static_cast<long long>(max_scroll) /
                        static_cast<long long>(thumb.track_space);
                    item_scroll_ = static_cast<size_t>(std::clamp<long long>(
                        static_cast<long long>(items_scrollbar_drag_scroll_) + delta,
                        0, static_cast<long long>(max_scroll)));
                }
            }
            return true;
        }
        if (mouse.button == ftxui::Mouse::Left && mouse.motion == ftxui::Mouse::Pressed) {
            if (page && variables_box_.Contain(mouse.x, mouse.y)) { OpenVariables(); return true; }
            if (page && more_options_box_.Contain(mouse.x, mouse.y)) { OpenVariableOptions(); return true; }
            if (page) {
                for (const auto& [id, box] : option_boxes_) {
                    if (!box.Contain(mouse.x, mouse.y)) continue;
                    ActivateVariableOption(id);
                    return true;
                }
            }
            if (add_action_box_.Contain(mouse.x, mouse.y)) { AddAction(); return true; }
            if (items_scrollbar_box_.Contain(mouse.x, mouse.y)) {
                if (total_items > visible_items && items_visible_rows_ > 0) {
                    const ScrollThumb thumb = ComputeScrollThumb(
                        items_visible_rows_, visible_items, total_items, item_scroll_, max_scroll);
                    if (thumb.track_space > 0) {
                        const int relative_y = std::clamp(
                            mouse.y - items_scrollbar_box_.y_min, 0,
                            static_cast<int>(items_visible_rows_) - 1);
                        const int thumb_top = std::clamp(
                            relative_y - static_cast<int>(thumb.thumb_height / 2), 0,
                            static_cast<int>(thumb.track_space));
                        item_scroll_ = (static_cast<size_t>(thumb_top) * max_scroll) /
                            thumb.track_space;
                        items_scrollbar_dragging_ = true;
                        items_scrollbar_drag_y_ = mouse.y;
                        items_scrollbar_drag_scroll_ = item_scroll_;
                    }
                }
                return true;
            }
            for (size_t i = 0; i < item_boxes_.size(); ++i) {
                if (!item_boxes_[i].Contain(mouse.x, mouse.y) || !page ||
                    page->items.empty()) continue;
                const ActionItem& clicked = page->items[
                    std::min(item_scroll_, page->items.size() - 1) + i];
                selected_item_id_ = clicked.id;
                for (size_t tab = 0; tab < copy_boxes_[i].size(); ++tab) {
                    if (copy_boxes_[i][tab].Contain(mouse.x, mouse.y)) {
                        previewed_item_id_ = clicked.id;
                        previewed_tab_index_ = tab;
                        if (CopyActionBlock(*page, clicked, tab) == CopyResult::Copied) {
                            FlashCopyCaption(selected_item_id_, tab);
                        }
                        break;
                    }
                }
                return true;
            }
        }
    }
    return false;
}
} // namespace textlt::actions
