#include "modal_json_tools.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "editor_popup.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/string.hpp"
#include "ftxui/screen/terminal.hpp"
#include "syntax_highlighter.hpp"

namespace textlt {
namespace {

using namespace ftxui;

constexpr std::array<const char*, 6> kTabs{
    "Document", "Query Builder", "Search", "Transform", "Compare", "Statistics",
};

struct TabGuidance {
    const char* first;
    const char* next;
};

constexpr std::array<TabGuidance, kTabs.size()> kTabGuidance{{
    {"Choose a command, then Run.", "Review Result before Apply."},
    {"Set Collection for a nested array.", "Add conditions, then Run Query."},
    {"Run Find Key or Find Value.", "Select a match, then choose an action."},
    {"Choose a transformation, then Run.", "Review Result before Apply."},
    {"Choose a command, then Run to enter the other JSON.", ""},
    {"Choose a report, then Run.", "Count and Type can use a JSON Pointer."},
}};
constexpr int kRunButtonWidth = 9;
constexpr int kCommandBarHeight = 3;

bool CompactCommandBar(int terminal_height) {
    return terminal_height < 20;
}

struct ToolCommand {
    const char* id;
    const char* label;
};

const std::array<std::vector<ToolCommand>, kTabs.size()> kCommands{{
    {{"format", "Format"}, {"minify", "Minify"}, {"validate", "Validate"}, {"parse", "Parse JSON"},
     {"sort_keys", "Sort Keys"}, {"escape_string", "Escape JSON String"}, {"unescape_string", "Unescape JSON String"}},
    {{"query", "Run Query"}, {"pointer", "Access JSON Pointer"}, {"filter_array", "Filter Array"},
     {"collection", "Set Collection"}, {"condition", "Add Condition"}, {"conditions", "Paths / Conditions"},
     {"remove_condition", "Remove Condition"}, {"fields", "Select Fields"}, {"sort", "Sort Results"},
     {"group", "Group Results"}, {"limit", "Limit Results"}, {"clear", "Clear Query"}},
    {{"find_key", "Find Key"}, {"find_value", "Find Value"}, {"navigate", "Navigate to Element"},
     {"copy_path", "Copy Path"}, {"copy_value", "Copy Value"}, {"insert_element", "Insert Element"},
     {"edit", "Edit Element"}, {"delete_element", "Delete Element"}, {"all_paths", "Show All Paths"}},
    {{"flatten", "Flatten"}, {"unflatten", "Unflatten"}, {"reverse_array", "Reverse Array"},
     {"remove_duplicates", "Remove Duplicates"}, {"sort_array", "Sort Array"},
     {"group_by_key", "Group by Key"}, {"extract_keys", "Extract All Keys"},
     {"extract_values", "Extract All Values"}, {"extract_paths", "Extract All Paths"}},
    {{"diff", "JSON Diff"}, {"patch", "JSON Patch"}, {"merge", "Merge"}, {"compare", "Compare JSON"}},
    {{"statistics", "JSON Statistics"}, {"element_count", "Element Count"}, {"element_type", "Element Type"},
     {"maximum_depth", "Maximum Nesting Depth"}, {"unique", "Unique Keys"}},
}};

std::string PathLabel(const std::string& path) {
    return path.empty() ? "(root)" : Json(path).dump();
}

} // namespace

void JsonToolsModal::Configure(const Theme& theme, Read read, Replace replace, Copy copy, OpenTab open_tab,
                               std::function<void()> close) {
    theme_ = &theme;
    read_ = std::move(read);
    replace_ = std::move(replace);
    copy_ = std::move(copy);
    open_tab_ = std::move(open_tab);
    close_ = std::move(close);

    const auto button = [&](std::string name, std::function<void()> click, ButtonRole role = ButtonRole::Default) {
        return Button(MakePopupFlatButtonOption(std::move(name), std::move(click), theme_, role));
    };
    const auto selector = [this](std::string label, std::function<bool()> is_selected,
                                 std::function<void()> on_click) {
        auto option = ButtonOption::Simple();
        option.label = std::move(label);
        option.on_click = std::move(on_click);
        option.transform = [this, is_selected = std::move(is_selected)](const EntryState& state) {
            return RenderModalTabButton(*theme_, state.label, is_selected(), state.focused || state.active);
        };
        return Button(std::move(option));
    };
    const auto source_button = [this](const std::string& label, int source) {
        auto option = ButtonOption::Simple();
        option.label = label;
        option.on_click = [this, source] {
            if (source != source_) SwitchSource();
        };
        option.transform = [this, source](const EntryState& state) {
            auto spec = ButtonSpecFromLabel(state.label, ButtonRole::Toggle, ButtonVariant::ColoredBrackets);
            spec.selected = source_ == source;
            spec.enabled = source == 0 || has_selection_;
            return RenderButton(*theme_, spec, state.focused || state.active);
        };
        return Button(std::move(option));
    };
    document_button_ = source_button(document_label_, 0);
    selection_button_ = source_button(selection_label_, 1);
    for (int i = 0; i < static_cast<int>(kTabs.size()); ++i) {
        tabs_.push_back(selector(kTabs[i], [this, i] { return i == tab_; }, [this, i] { SelectTab(i); }));
    }
    const auto menu = [this](const std::vector<std::string>& labels, int& selected, std::function<void()> enter) {
        MenuOption option = MenuOption::Vertical();
        option.on_enter = std::move(enter);
        option.entries_option.transform = [this](const EntryState& entry) {
            auto row = hbox({text(" " + entry.label), filler()});
            if (entry.state) row = row | bold;
            if (entry.focused || entry.active) {
                return row | bgcolor(theme_->modal_selected_item_bg) | color(theme_->modal_selected_item_fg);
            }
            return row | color(theme_->modal_text_color);
        };
        return Menu(&labels, &selected, std::move(option));
    };
    commands_ = menu(command_labels_, command_index_, [this] { RunSelected(); });
    paths_ = menu(path_labels_, path_index_, [this] {
        if (tab_ == Search) RunSearchAction("navigate");
        if (tab_ == QueryBuilder && !path_values_.empty()) RunQueryAction("condition");
    });
    conditions_ = menu(condition_labels_, condition_index_, [] {});
    auto run_option = MakePopupFlatButtonOption("Run", [this] { RunSelected(); }, theme_, ButtonRole::Primary);
    run_option.transform = [this](const EntryState& state) {
        const auto spec = ButtonSpecFromLabel(state.label, ButtonRole::Primary);
        const bool focused = state.focused || state.active;
        if (CompactCommandBar(Terminal::Size().dimy)) {
            return RenderButton(*theme_, WithButtonVariant(spec, ButtonVariant::ColoredBrackets), focused) | bold;
        }
        const auto edge = focused ? theme_->button_primary : theme_->modal_border;
        return vbox({
            separatorLight() | color(edge),
            hbox({filler(), RenderModalFlatButton(*theme_, spec, focused) | bold, filler()}),
            separatorLight() | color(edge),
        }) | size(WIDTH, EQUAL, kRunButtonWidth);
    };
    run_ = Button(std::move(run_option));
    actions_ = {
        button("Reset", [this] { Reset(); }),
        button("Copy Result", [this] { CopyText(DisplayedResult()); }),
        button("Open in New Tab", [this] {
            auto text = DisplayedResult();
            Close();
            open_tab_(text);
        }),
        button("Apply", [this] { Apply(); }, ButtonRole::Primary),
        button("Close", [this] { Close(); }, ButtonRole::Cancel),
    };

    for (auto* preview : {&original_, &result_}) {
        preview->component = CatchEvent(Renderer([](bool) { return text(""); }),
            [this, preview](Event event) { return PreviewEvent(*preview, std::move(event)); });
    }

    Components main = tabs_;
    main.push_back(commands_);
    main.push_back(run_);
    main.push_back(Maybe(paths_, [this] {
        return (tab_ == Search || (tab_ == QueryBuilder && !showing_conditions_)) && !path_labels_.empty();
    }));
    main.push_back(Maybe(conditions_, [this] {
        return tab_ == QueryBuilder && showing_conditions_ && !condition_labels_.empty();
    }));
    main.insert(main.end(), {original_.component, result_.component});
    main.push_back(document_button_);
    main.push_back(Maybe(selection_button_, [this] { return has_selection_; }));
    main.insert(main.end(), actions_.begin(), actions_.end());

    Components popup_controls;
    for (std::size_t i = 0; i < inputs_.size(); ++i) {
        InputOption option;
        option.multiline = true;
        option.cursor_position = &input_cursors_[i];
        option.transform = [this](InputState state) { return theme_->InputTransform(std::move(state)); };
        inputs_[i] = ClipboardController::MakeInput(&input_values_[i], "", option);
        popup_controls.push_back(Maybe(inputs_[i], [this, i] { return i < fields_.size(); }));
    }
    popup_apply_ = button("Apply", [this] { SubmitPopup(); }, ButtonRole::Primary);
    popup_close_ = Button(MakePopupHeaderCloseButtonOption([this] { DismissPopup(); }, theme_));
    popup_controls.insert(popup_controls.end(), {popup_apply_, popup_close_});
    popup_ = Container::Vertical(std::move(popup_controls));

    auto tabs = Container::Tab({Container::Vertical(std::move(main)), popup_}, &layer_);
    view_ = CatchEvent(Renderer(tabs, [this] { return Render(); }), [this](Event event) {
        if (event == Event::Escape) {
            if (layer_ != 0) DismissPopup();
            else Close();
            return true;
        }
        if (layer_ != 0 && (event == Event::Return || event.input() == "\x0a") &&
            std::any_of(inputs_.begin(), inputs_.end(), [](const Component& input) { return input->Focused(); })) {
            SubmitPopup();
            return true;
        }
        if (layer_ == 0 && commands_->Focused() &&
            (event == Event::ArrowLeft || event == Event::ArrowRight)) {
            const int count = static_cast<int>(kTabs.size());
            SelectTab((tab_ + (event == Event::ArrowRight ? 1 : count - 1)) % count);
            return true;
        }
        return false;
    });
}

bool JsonToolsModal::Open() {
    std::string text;
    error_.clear();
    if (!read_(ProcessorTarget::Document, text, error_)) return false;
    sessions_[0].SetSource(std::move(text));
    std::string selection_error;
    has_selection_ = read_(ProcessorTarget::Selection, text, selection_error);
    sessions_[1].SetSource(has_selection_ ? std::move(text) : std::string{});
    source_ = has_selection_ ? 1 : 0;
    queries_ = {};
    showing_conditions_ = showing_matches_ = false;
    DismissPopup();
    status_.clear();
    open_ = true;
    SelectTab(Document);
    RefreshPreviews(true);
    return true;
}

void JsonToolsModal::Close() {
    open_ = false;
    DismissPopup();
    close_();
}

ProcessorTarget JsonToolsModal::Target() const {
    return source_ == 0 ? ProcessorTarget::Document : ProcessorTarget::Selection;
}

void JsonToolsModal::SwitchSource() {
    if (!has_selection_) return;
    source_ = 1 - source_;
    showing_matches_ = !Session().Matches().empty();
    status_.clear();
    error_.clear();
    RefreshLists();
    RefreshPreviews(true);
}

void JsonToolsModal::SelectTab(int tab) {
    tab_ = tab;
    command_index_ = 0;
    command_labels_.clear();
    for (const auto& command : kCommands[tab_]) command_labels_.emplace_back(command.label);
    RefreshLists();
    commands_->TakeFocus();
}

void JsonToolsModal::RefreshLists() {
    path_values_.clear();
    path_labels_.clear();
    condition_labels_.clear();
    const auto& query = queries_[source_];
    if (tab_ == Search && showing_matches_) {
        path_values_ = Session().Matches();
    } else if (tab_ == Search || tab_ == QueryBuilder) {
        try {
            const auto json = ParseJson(Session().Working(), "Input JSON");
            if (tab_ == Search) {
                for (const auto& path : ListJsonPaths(json)) path_values_.push_back(path.path);
            } else {
                const auto& collection = json.at(JsonPointer(query.collection));
                std::unordered_set<std::string> seen;
                if (collection.is_array()) {
                    for (const auto& row : collection) {
                        for (const auto& path : ListJsonPaths(row)) {
                            if (seen.insert(path.path).second) path_values_.push_back(path.path);
                        }
                    }
                } else {
                    for (const auto& path : ListJsonPaths(collection)) path_values_.push_back(path.path);
                }
            }
        } catch (const std::exception&) {
            // Invalid input is reported by the selected operation.
        }
    }
    for (const auto& path : path_values_) path_labels_.push_back(PathLabel(path));
    for (const auto& condition : query.conditions) {
        const std::string join = condition_labels_.empty() ? "" : condition.or_with_previous ? "OR " : "AND ";
        condition_labels_.push_back(join + PathLabel(condition.pointer) + " " +
                                    condition.operation + " " + condition.value);
    }
    path_index_ = std::clamp(path_index_, 0, std::max(0, static_cast<int>(path_labels_.size()) - 1));
    condition_index_ = std::clamp(condition_index_, 0, std::max(0, static_cast<int>(condition_labels_.size()) - 1));
}

std::string JsonToolsModal::SelectedPath() const {
    return path_values_.empty() ? std::string{} : path_values_.at(path_index_);
}

void JsonToolsModal::RunSelected() {
    if (command_index_ < 0 || command_index_ >= static_cast<int>(kCommands[tab_].size())) return;
    const std::string action = kCommands[tab_][command_index_].id;
    error_.clear();
    status_.clear();
    if (tab_ == QueryBuilder && action != "pointer" && action != "filter_array") RunQueryAction(action);
    else if (tab_ == Search) RunSearchAction(action);
    else if (action == "unique") {
        if (Session().ShowUniqueKeys(error_)) RefreshPreviews();
    } else RunProcessor(action);
}

void JsonToolsModal::RunProcessor(const std::string& operation) {
    const auto* tool = FindJsonTool(operation);
    if (!tool) return;
    auto run = [this, operation, tool] {
        std::unordered_map<std::string, std::string> params;
        for (std::size_t i = 0; i < tool->params.size(); ++i) {
            params.emplace(tool->params[i].id, FieldValue(i));
        }
        if (Session().Run(operation, params, error_)) {
            status_ = operation == "validate" ? Session().Result() : tool->name + " completed.";
            if (tool->output == TextParserOutput::TransformText) showing_matches_ = false;
            RefreshLists();
            RefreshPreviews();
        }
    };
    if (tool->params.empty()) {
        run();
        return;
    }
    std::vector<Field> fields;
    for (const auto& param : tool->params) {
        fields.push_back({param.label, param.id == "pointer" && operation != "pointer" ? SelectedPath() : param.default_value,
                          param.description});
    }
    Prompt(tool->name, std::move(fields), std::move(run));
}

void JsonToolsModal::RunSearchAction(const std::string& action) {
    error_.clear();
    if (action == "find_key" || action == "find_value") {
        const bool by_key = action == "find_key";
        Prompt(by_key ? "Find Key" : "Find Value",
            {{by_key ? "Key" : "JSON Value", "", by_key ? "Enter the exact object key." : "Use quotes around strings."}},
            [this, by_key] {
                if (Session().Search(by_key, FieldValue(0), error_)) {
                    showing_matches_ = true;
                    path_index_ = 0;
                    const auto count = Session().Matches().size();
                    status_ = std::to_string(count) + (count == 1 ? " match" : " matches");
                    RefreshLists();
                    RefreshPreviews();
                }
            });
        return;
    }
    if (action == "all_paths") {
        showing_matches_ = false;
        RefreshLists();
        return;
    }
    if (action == "insert_element" || action == "edit" || action == "delete_element") {
        const auto path = SelectedPath();
        std::string value;
        if (action == "edit" && !path_values_.empty()) {
            try {
                value = ParseJson(Session().Working(), "Input JSON").at(JsonPointer(path)).dump();
            } catch (const std::exception& failure) {
                error_ = failure.what();
                return;
            }
        }
        std::vector<Field> fields{{"JSON Pointer", action == "insert_element" ? "" : path,
            action == "insert_element" ? "Use /key/0 to insert or /key/- to append." : "Leave blank for the root."}};
        if (action != "delete_element") fields.push_back({"JSON Value", value, "Use quotes around strings."});
        Prompt(action == "edit" ? "Edit Element" : action == "delete_element" ? "Delete Element" : "Insert Element",
            std::move(fields), [this, action] {
                const auto pointer = FieldValue(0);
                const bool changed = action == "delete_element"
                    ? Session().Run("delete_element", {{"pointer", pointer}}, error_)
                    : Session().SetElement(pointer, FieldValue(1), action == "insert_element", error_);
                if (changed) {
                    showing_matches_ = false;
                    RefreshLists();
                    RefreshPreviews();
                    status_ = "Element updated in the working result.";
                }
            });
        return;
    }
    if (path_values_.empty()) {
        error_ = "Select a JSON path first.";
        return;
    }
    const auto path = SelectedPath();
    if (action == "copy_path") {
        CopyText(path);
        return;
    }
    try {
        const auto json = ParseJson(Session().Working(), "Input JSON");
        if (action == "copy_value") {
            CopyText(json.at(JsonPointer(path)).dump(2));
        } else {
            const auto paths = ListJsonPaths(json);
            const auto entry = std::find_if(paths.begin(), paths.end(), [&](const auto& candidate) {
                return candidate.path == path;
            });
            if (entry != paths.end()) {
                navigation_preview_ = json.dump(2);
                SetPreview(result_, *navigation_preview_);
                result_.marked = static_cast<int>(entry->line);
                result_.top = result_.marked;
                result_.component->TakeFocus();
                status_ = "Working element " + PathLabel(path);
            }
        }
    } catch (const std::exception& failure) {
        error_ = failure.what();
    }
}

void JsonToolsModal::RunQueryAction(const std::string& action) {
    auto& query = queries_[source_];
    const auto path = SelectedPath();
    if (action == "query") {
        if (Session().Query(query, error_)) {
            showing_matches_ = false;
            RefreshLists();
            RefreshPreviews();
            status_ = "Query results staged.";
        }
    } else if (action == "clear") {
        query = {};
        showing_conditions_ = false;
        RefreshLists();
        status_ = "Query cleared.";
    } else if (action == "conditions") {
        showing_conditions_ = !showing_conditions_;
        if (showing_conditions_ && !condition_labels_.empty()) conditions_->TakeFocus();
        if (!showing_conditions_ && !path_labels_.empty()) paths_->TakeFocus();
    } else if (action == "remove_condition") {
        if (query.conditions.empty()) {
            error_ = "There are no conditions to remove.";
        } else {
            query.conditions.erase(query.conditions.begin() + condition_index_);
            RefreshLists();
        }
    } else if (action == "collection") {
        Prompt("Set Collection", {{"Array Pointer", query.collection.empty() ? path : query.collection,
              "Leave blank for the root array."}}, [this, &query] {
            try {
                const auto value = ParseJson(Session().Working(), "Input JSON");
                if (!value.at(JsonPointer(FieldValue(0))).is_array()) throw std::runtime_error("Select an array.");
                query.collection = FieldValue(0);
                RefreshLists();
                status_ = "Collection " + PathLabel(query.collection);
            } catch (const std::exception& failure) { error_ = failure.what(); }
        });
    } else if (action == "condition") {
        Prompt("Add Condition", {{"Field Pointer", path, "Relative to each item. Blank matches the item itself."},
             {"Operator", "=", "Use =, !=, <, >, <=, >=, contains, or exists."},
             {"JSON Value", "", "Use quotes around strings. Leave blank for exists."},
             {"Connector", "AND", "AND takes precedence over OR."}}, [this, &query] {
            const auto connector = FieldValue(3);
            if (connector != "AND" && connector != "OR") {
                error_ = "Connector must be AND or OR.";
                return;
            }
            try {
                JsonCondition condition{FieldValue(0), FieldValue(1), FieldValue(2), connector == "OR"};
                JsonQuery check;
                check.conditions.push_back(condition);
                RunJsonQuery(Json::array(), check);
                query.conditions.push_back(std::move(condition));
                showing_conditions_ = true;
                RefreshLists();
                condition_index_ = static_cast<int>(query.conditions.size()) - 1;
            } catch (const std::exception& failure) { error_ = failure.what(); }
        });
    } else if (action == "fields") {
        auto defaults = query.fields.empty() && !path.empty() ? Json::array({path}) : Json(query.fields);
        Prompt("Select Fields", {{"Field Pointers", defaults.dump(), "A JSON array of relative pointers. [] keeps all fields."}},
            [this, &query] {
                try {
                    const auto fields = ParseJson(FieldValue(0), "Fields").get<std::vector<std::string>>();
                    for (const auto& field : fields) { const JsonPointer checked(field); }
                    query.fields = fields;
                    status_ = std::to_string(fields.size()) + " projection fields";
                } catch (const std::exception& failure) { error_ = failure.what(); }
            });
    } else if (action == "sort" || action == "group") {
        const bool sort = action == "sort";
        const auto& current = sort ? query.sort : query.group;
        std::vector<Field> fields{{"Field Pointer", current.value_or(path), "Relative pointer. Use - to clear."}};
        if (sort) fields.push_back({"Direction", query.descending ? "desc" : "asc", "Use asc or desc."});
        Prompt(sort ? "Sort Results" : "Group Results", std::move(fields), [this, &query, sort] {
            try {
                const auto field = FieldValue(0);
                std::optional<std::string> pointer;
                if (field != "-") pointer = JsonPointer(field).to_string();
                if (sort) {
                    const auto direction = FieldValue(1);
                    if (direction != "asc" && direction != "desc") throw std::runtime_error("Use asc or desc.");
                    query.sort = std::move(pointer);
                    query.descending = direction == "desc";
                } else query.group = std::move(pointer);
                status_ = sort ? "Sort updated." : "Grouping updated.";
            } catch (const std::exception& failure) { error_ = failure.what(); }
        });
    } else if (action == "limit") {
        Prompt("Limit Results", {{"Maximum Rows", query.limit ? std::to_string(*query.limit) : "", "Leave blank for no limit."}},
            [this, &query] {
                const auto value = FieldValue(0);
                if (value.empty()) query.limit.reset();
                else {
                    std::size_t count = 0;
                    const auto end = value.data() + value.size();
                    const auto parsed = std::from_chars(value.data(), end, count);
                    if (parsed.ec != std::errc{} || parsed.ptr != end) {
                        error_ = "Enter a nonnegative whole number.";
                        return;
                    }
                    query.limit = count;
                }
                status_ = "Limit updated.";
            });
    }
}

void JsonToolsModal::SetPreview(Preview& preview, const std::string& value) {
    preview.top = 0;
    preview.left = 0;
    preview.marked = -1;
    preview.lines.clear();
    std::istringstream input(value);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        preview.lines.push_back(std::move(line));
    }
}

const std::string& JsonToolsModal::DisplayedResult() const {
    return navigation_preview_ ? *navigation_preview_ : Session().Result();
}

void JsonToolsModal::RefreshPreviews(bool refresh_original) {
    navigation_preview_.reset();
    if (refresh_original) SetPreview(original_, Session().Original());
    SetPreview(result_, Session().Result());
}

bool JsonToolsModal::PreviewEvent(Preview& preview, Event event) {
    if (event.is_mouse()) {
        const auto& mouse = event.mouse();
        if (!preview.box.Contain(mouse.x, mouse.y)) return false;
        if (mouse.button == Mouse::Left && mouse.motion == Mouse::Pressed) {
            preview.component->TakeFocus();
            return true;
        }
        if (mouse.button == Mouse::WheelUp) preview.top -= 3;
        else if (mouse.button == Mouse::WheelDown) preview.top += 3;
        else return false;
    } else {
        if (!preview.component->Focused()) return false;
        if (event == Event::ArrowUp) --preview.top;
        else if (event == Event::ArrowDown) ++preview.top;
        else if (event == Event::PageUp) preview.top -= preview.height;
        else if (event == Event::PageDown) preview.top += preview.height;
        else if (event == Event::Home) preview.top = preview.left = 0;
        else if (event == Event::End) preview.top = static_cast<int>(preview.lines.size());
        else if (event == Event::ArrowLeft) preview.left = std::max(0, preview.left - 4);
        else if (event == Event::ArrowRight) {
            const int end = std::min(static_cast<int>(preview.lines.size()), preview.top + preview.height);
            int max_left = 0;
            for (int line = preview.top; line < end; ++line) {
                max_left = std::max(max_left, string_width(preview.lines[line]) - preview.width);
            }
            preview.left = std::min(preview.left + 4, max_left);
        }
        else return false;
    }
    preview.top = std::clamp(preview.top, 0,
        std::max(0, static_cast<int>(preview.lines.size()) - preview.height));
    return true;
}

Element JsonToolsModal::RenderPreview(Preview& preview, int width, int height, const std::string& title) {
    preview.height = std::max(1, height - 1);
    preview.width = std::max(1, width);
    preview.top = std::clamp(preview.top, 0, std::max(0, static_cast<int>(preview.lines.size()) - preview.height));
    const auto focused_color = preview.component->Focused() ? theme_->modal_accent : theme_->modal_text_color;
    auto header = text(" " + title) | bold | color(focused_color);
    if (preview.component->Focused()) header = header | underlined;
    Elements lines;
    const auto end = std::min(static_cast<int>(preview.lines.size()), preview.top + preview.height);
    for (int i = preview.top; i < end; ++i) {
        const auto& source = preview.lines[i];
        Elements spans;
        for (const auto& token : SyntaxHighlighter::TokenizeLine(source, "preview.json")) {
            const auto part = source.substr(token.start, token.length);
            auto element = text(part);
            element = element | color(token.style == SyntaxHighlighter::Style::Normal
                ? theme_->modal_text_color : SyntaxHighlighter::ColorForStyle(token.style, *theme_));
            spans.push_back(std::move(element));
        }
        auto line = hbox(std::move(spans)) | focusPosition(preview.left + width / 2, 0) |
                    xframe | size(WIDTH, EQUAL, width);
        if (i == preview.marked) line = line | bgcolor(theme_->modal_selected_item_bg) |
            color(theme_->modal_selected_item_fg) | bold;
        lines.push_back(std::move(line));
    }
    const std::string indicator = preview.lines.empty() ? "" :
        std::to_string(preview.top + 1) + "/" + std::to_string(preview.lines.size()) + " ";
    return vbox({
        hbox({std::move(header), filler(), text(indicator) | color(focused_color)}),
        vbox(std::move(lines)) | size(HEIGHT, EQUAL, preview.height),
    }) | size(WIDTH, EQUAL, width) | reflect(preview.box);
}

Element JsonToolsModal::Render() {
    const auto terminal = Terminal::Size();
    const int width = std::max(24, terminal.dimx - 2);
    const int height = std::max(12, terminal.dimy - 2);
    Elements rows{text(" JSON Tools") | bold | color(theme_->modal_accent)};

    const bool narrow = width < 79;
    const auto tab_row = [&](int first, int last) {
        Elements controls;
        for (int i = first; i < last; ++i) {
            controls.push_back(tabs_[i]->Render());
        }
        controls.push_back(filler());
        return hbox(std::move(controls));
    };
    if (narrow) {
        rows.push_back(tab_row(0, 3));
        rows.push_back(tab_row(3, 6));
    } else rows.push_back(tab_row(0, 6));

    const bool compact_command_bar = CompactCommandBar(terminal.dimy);
    const int command_bar_height = compact_command_bar ? 2 : kCommandBarHeight;
    const int header_rows = static_cast<int>(rows.size()) + command_bar_height;
    const auto& guidance = kTabGuidance[tab_];
    std::string hint = guidance.first;
    if (!compact_command_bar && *guidance.next) hint += std::string(" ") + guidance.next;
    const auto command = command_index_ >= 0 && command_index_ < static_cast<int>(command_labels_.size())
        ? command_labels_[command_index_] : std::string{};
    Elements command_header{text(command) | bold | color(theme_->modal_accent), filler()};
    if (width >= 60) {
        command_header.push_back(text("Enter on a command  ") | dim);
    }
    rows.push_back(hbox({
        text(" "),
        run_->Render(),
        text("  "),
        vbox({
            hbox(std::move(command_header)),
            paragraph(hint) | size(HEIGHT, LESS_THAN, command_bar_height - 1),
        }) | xflex,
    }) | size(HEIGHT, EQUAL, command_bar_height));

    const bool show_error = layer_ == 0 && !error_.empty();
    const int status_width = string_width(status_);
    // The label, brackets, and button padding take 18 columns.
    const int source_width = string_width(document_label_) + string_width(selection_label_) + 18;
    const bool wrap_source = width < source_width;
    const bool separate_status = show_error || (status_width > 0 && width < source_width + status_width + 3);
    const int status_rows = show_error ? std::clamp(1 + string_width(error_) / width, 1, 3)
                                      : static_cast<int>(separate_status);
    const int source_rows = wrap_source ? 2 : 1;
    const int footer_rows = width < 62 ? 2 : 1;
    const int body_room = height - header_rows - footer_rows - status_rows - source_rows;
    const bool space_after_run = body_room > 4;
    if (space_after_run) rows.push_back(text(""));
    const int body_height = std::max(4, body_room - static_cast<int>(space_after_run));
    const int controls_width = std::min(29, std::max(14, width / 3));
    constexpr int column_gap = 2;
    const int preview_width = width - controls_width - column_gap;
    const bool has_list = tab_ == Search || tab_ == QueryBuilder;
    const int command_room = has_list ? std::min(body_height / 2, body_height - 3) : body_height;
    const int command_height = std::min(static_cast<int>(command_labels_.size()), command_room);
    Elements controls{
        commands_->Render() | frame | vscroll_indicator | size(HEIGHT, EQUAL, command_height),
    };
    if (has_list) {
        const int list_height = body_height - command_height - 2;
        const bool conditions = tab_ == QueryBuilder && showing_conditions_;
        controls.push_back(text(""));
        controls.push_back(text(conditions ? " Conditions" : showing_matches_ && tab_ == Search ? " Matches" : " Paths") |
                           bold | color(theme_->modal_accent));
        const auto& entries = conditions ? condition_labels_ : path_labels_;
        auto list = entries.empty() ? text(" None") : (conditions ? conditions_ : paths_)->Render();
        controls.push_back(list | frame | vscroll_indicator | size(HEIGHT, EQUAL, list_height));
    }

    const std::string result_title = result_.marked >= 0 ? "Working JSON" :
        Session().HasReport() ? "Result · report" : "Result";
    Element previews;
    if (preview_width >= 66) {
        const int left = (preview_width - 1) / 2;
        previews = hbox({
            RenderPreview(original_, left, body_height, "Original"),
            text(" "),
            RenderPreview(result_, preview_width - left - 1, body_height, result_title),
        });
    } else {
        const int top = body_height / 2;
        previews = vbox({RenderPreview(original_, preview_width, top, "Original"),
                         RenderPreview(result_, preview_width, body_height - top, result_title)});
    }
    rows.push_back(hbox({
        vbox(std::move(controls)) | size(WIDTH, EQUAL, controls_width),
        text(" ") | bgcolor(theme_->modal_input_bg),
        text(" ") | size(WIDTH, EQUAL, column_gap - 1),
        std::move(previews),
    }) | size(HEIGHT, EQUAL, body_height));
    auto status = text(" " + status_) | color(theme_->modal_text_color);
    if (show_error) {
        rows.push_back(paragraph(" " + error_) | color(theme_->modal_accent) | size(HEIGHT, EQUAL, status_rows));
    } else if (separate_status) {
        rows.push_back(std::move(status));
    }

    auto source_label = text(" Source ") | color(theme_->modal_accent);
    if (wrap_source) {
        rows.push_back(hbox({std::move(source_label), document_button_->Render()}));
        rows.push_back(hbox({text("        "), selection_button_->Render()}));
    } else {
        rows.push_back(hbox({
            separate_status ? text("") : std::move(status),
            filler(),
            std::move(source_label),
            document_button_->Render(),
            text(" "),
            selection_button_->Render(),
            text(" "),
        }));
    }
    const auto action_row = [&](std::size_t first, std::size_t last) {
        Elements buttons{filler()};
        for (std::size_t i = first; i < last; ++i) buttons.push_back(actions_[i]->Render());
        return hbox(std::move(buttons));
    };
    if (footer_rows == 2) {
        rows.push_back(action_row(0, 3));
        rows.push_back(action_row(3, 5));
    } else rows.push_back(action_row(0, 5));

    auto main = vbox(std::move(rows)) | size(WIDTH, EQUAL, width) | size(HEIGHT, EQUAL, height) |
                color(theme_->modal_text_color) | bgcolor(theme_->modal_background) | clear_under;
    if (layer_ == 0) return main;
    return dbox({std::move(main), RenderPopup() | clear_under | center});
}

Element JsonToolsModal::RenderPopup() {
    const auto terminal = Terminal::Size();
    const int width = std::max(22, std::min(68, terminal.dimx - 4));
    const int input_height = terminal.dimy >= 30 && fields_.size() < 3 ? 4 : 1;
    Elements body;
    Elements form;
    std::string hint;
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        const auto input = inputs_[i]->Render() | size(HEIGHT, LESS_THAN, input_height);
        const auto label = text(" " + fields_[i].label) | size(WIDTH, EQUAL, std::min(18, width / 3));
        form.push_back(hbox({label, RenderEditorPopupInput(input, *theme_) | xflex}));
        if (inputs_[i]->Focused()) hint = fields_[i].hint;
    }
    if (!hint.empty()) form.push_back(paragraph(hint) | dim);
    if (!error_.empty()) form.push_back(paragraph(error_) | color(theme_->modal_accent));
    const int form_height = std::max(3, terminal.dimy - 5);
    body.push_back(vbox(std::move(form)) | yframe | size(HEIGHT, LESS_THAN, form_height));
    body.push_back(hbox({filler(), popup_apply_->Render()}));
    return RenderEditorPopup(popup_title_, popup_close_->Render(), vbox(std::move(body)), width, *theme_);
}

void JsonToolsModal::Prompt(std::string title, std::vector<Field> fields, std::function<void()> submit) {
    popup_title_ = std::move(title);
    fields_ = std::move(fields);
    submit_ = std::move(submit);
    error_.clear();
    for (std::size_t i = 0; i < fields_.size(); ++i) {
        input_values_[i] = fields_[i].value;
        input_cursors_[i] = static_cast<int>(input_values_[i].size());
    }
    layer_ = 1;
    inputs_.front()->TakeFocus();
}

void JsonToolsModal::SubmitPopup() {
    if (!submit_) return;
    for (std::size_t i = 0; i < fields_.size(); ++i) fields_[i].value = input_values_[i];
    error_.clear();
    submit_();
    if (error_.empty()) DismissPopup();
}

void JsonToolsModal::DismissPopup() {
    layer_ = 0;
    fields_.clear();
    submit_ = {};
    error_.clear();
}

void JsonToolsModal::Apply() {
    error_.clear();
    if (Session().Original() == Session().Working()) {
        status_ = "No staged changes to apply.";
        return;
    }
    std::string current;
    if (!read_(Target(), current, error_)) return;
    if (current != Session().Original()) {
        error_ = "The source changed. Reopen JSON Tools before applying.";
        return;
    }
    if (replace_(Target(), Session().Working(), error_)) Close();
}

void JsonToolsModal::Reset() {
    Session().SetSource(Session().Original());
    queries_[source_] = {};
    showing_matches_ = showing_conditions_ = false;
    error_.clear();
    status_ = "Reset to the original input.";
    RefreshLists();
    RefreshPreviews(true);
}

void JsonToolsModal::CopyText(const std::string& value) {
    error_.clear();
    if (copy_(value)) status_ = "Copied.";
    else error_ = ClipboardController::kWriteFailed;
}

} // namespace textlt
