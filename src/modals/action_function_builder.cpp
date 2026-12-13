#include "modals/action_function_builder.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

#include <c_api/formulon_c.h>

#include "editor/clipboard_controller.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/component_options.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/string.hpp"
#include "sheet/function_descriptions.hpp"
#include "ui_button.hpp"

namespace textlt {
namespace {
using namespace ftxui;

const std::vector<std::string> kCategories{"All", "Date & time", "Text", "Math", "Conditions"};
const std::vector<std::string> kFormats{"Keep date", "yyyy-mm-dd", "dd.mm.yyyy",
    "yyyymmdd", "yyyy-mm-dd hh:mm", "dd.mm.yyyy hh:mm"};

struct Function {
    std::string_view name;
    int category;
    const sheet_resources::FunctionDescription* description;
    size_t required;
    std::optional<size_t> maximum;

    bool DateResult() const {
        return name == "TODAY" || name == "NOW" || name == "DATE" || name == "EDATE" || name == "EOMONTH";
    }

    std::string Label(size_t index) const {
        if (description && index < description->arguments.size())
            return std::string(description->arguments.begin()[index]);
        if (name == "IFS") return (index % 2 == 0 ? "Condition " : "Result ") + std::to_string(index / 2 + 1);
        if (name == "SWITCH")
            return index % 2 == 1 ? "Value or default" : "Result " + std::to_string(index / 2);
        return "Argument " + std::to_string(index + 1);
    }
};

const std::vector<Function>& Catalog() {
    static const auto catalog = [] {
        const std::initializer_list<std::string_view> groups[] = {
            {"TODAY", "NOW", "DATE", "YEAR", "MONTH", "DAY", "EDATE", "EOMONTH", "DAYS", "WEEKDAY"},
            {"TEXT", "CONCAT", "TEXTJOIN", "LEFT", "RIGHT", "MID", "LEN", "TRIM", "UPPER", "LOWER", "SUBSTITUTE", "REPLACE"},
            {"SUM", "AVERAGE", "MIN", "MAX", "ROUND", "ROUNDUP", "ROUNDDOWN", "ABS", "MOD", "POWER", "SQRT"},
            {"IF", "IFS", "AND", "OR", "NOT", "IFERROR", "IFNA", "SWITCH"},
        };
        std::vector<Function> entries;
        for (int i = 0; i < 4; ++i) {
            for (auto name : groups[i]) {
                fm_function_metadata_info_t info{};
                info.struct_size = sizeof(info);
                int32_t present = 0;
                if (fm_get_function_metadata(name.data(), &present, &info) != FM_STATUS_OK ||
                    !present || info.availability == FM_FUNCTION_AVAILABILITY_UNAVAILABLE_STUB) continue;
                const auto& descriptions = sheet_resources::kFunctionDescriptions;
                const auto found = std::find_if(std::begin(descriptions), std::end(descriptions),
                    [name](const auto& entry) { return entry.name == name; });
                entries.push_back({name, i + 1, found == std::end(descriptions) ? nullptr : &*found,
                    info.min_arity, info.has_max_arity ? std::optional<size_t>(info.max_arity) : std::nullopt});
            }
        }
        return entries;
    }();
    return catalog;
}

std::string Upper(std::string value) {
    for (auto& ch : value) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return value;
}

std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == text.npos ? std::string_view{} :
        text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string Quote(std::string_view text) {
    std::string result = "\"";
    for (char ch : text) {
        if (ch == '"') result += '"';
        result += ch;
    }
    return result + '"';
}

std::optional<std::string> Unquote(std::string_view text) {
    if (text.size() < 2 || text.front() != '"' || text.back() != '"') return std::nullopt;
    std::string value;
    for (size_t i = 1; i + 1 < text.size(); ++i) {
        if (text[i] == '"' && (++i + 1 >= text.size() || text[i] != '"')) return std::nullopt;
        value += text[i];
    }
    return value;
}

struct Call {
    const Function* function;
    std::vector<std::string_view> arguments;
};

std::optional<Call> ParseCall(std::string_view text) {
    text = Trim(text);
    const size_t open = text.find('(');
    if (open == text.npos || text.back() != ')') return std::nullopt;
    const auto name = Upper(std::string(Trim(text.substr(0, open))));
    const auto& catalog = Catalog();
    const auto found = std::find_if(catalog.begin(), catalog.end(),
        [&](const auto& entry) { return entry.name == name; });
    if (found == catalog.end()) return std::nullopt;

    Call call{&*found, {}};
    std::string closers;
    char quote = 0;
    size_t start = open + 1;
    for (size_t i = start; i < text.size(); ++i) {
        const char ch = text[i];
        if (quote) {
            if (ch == quote && i + 1 < text.size() && text[i + 1] == quote) ++i;
            else if (ch == quote) quote = 0;
        } else if (ch == '"' || ch == '\'') {
            quote = ch;
        } else if (ch == '(' || ch == '[' || ch == '{') {
            closers += ch == '(' ? ')' : ch == '[' ? ']' : '}';
        } else if (ch == ')' || ch == ']' || ch == '}') {
            if (!closers.empty() && ch == closers.back()) {
                closers.pop_back();
            } else if (closers.empty() && ch == ')' && i + 1 == text.size()) {
                const auto last = Trim(text.substr(start, i - start));
                if (!last.empty() || !call.arguments.empty()) call.arguments.push_back(last);
                return call;
            } else {
                return std::nullopt;
            }
        } else if (ch == ',' && closers.empty()) {
            call.arguments.push_back(Trim(text.substr(start, i - start)));
            start = i + 1;
        }
    }
    return std::nullopt;
}

bool TextByDefault(std::string_view name, size_t index) {
    return (name == "TEXT" && index == 1) || (name == "TEXTJOIN" && index == 0) ||
        (name == "SUBSTITUTE" && (index == 1 || index == 2)) || (name == "REPLACE" && index == 3);
}

bool ValidExpression(const std::string& formula) {
    const char* canonical = nullptr;
    const auto converted = actions::ActionFormulaForValidation(formula);
    return fm_canonicalize_formula(converted.c_str(), "win-365-en_US", nullptr, &canonical) == FM_STATUS_OK;
}
} // namespace

struct ActionFunctionBuilder::State {
    struct Argument {
        std::string value;
        bool text = false;
        int cursor = 0;
        Component input;
    };

    const Theme& theme;
    Component root = Container::Vertical({});
    Component browse, edit, fields = Container::Vertical({});
    Component search, categories, list, formats, add, mode, variable, change;
    std::string target, query;
    std::vector<const Function*> matches;
    std::vector<std::string> labels, names;
    std::vector<Box> list_boxes;
    std::vector<std::unique_ptr<Argument>> arguments;
    const Function* selected = nullptr;
    const Function* pending = nullptr;
    int category = 0, choice = 0, format = 0, picked = 0;
    int width = 80, height = 24;
    bool category_open = false, format_open = false, variable_open = false;
    bool dirty = true;
    std::optional<std::string> formula;
    std::string result;
    std::string feedback;
    bool error = false;
    Preview preview;

    explicit State(const Theme& current_theme) : theme(current_theme) {
        InputOption input;
        input.multiline = false;
        input.on_change = [this] { Filter(); };
        search = CatchEvent(ClipboardController::MakeInput(&query, "Search functions", input),
            [this](Event event) {
                if (event != Event::Return && event != Event::ArrowDown) return false;
                Filter();
                if (event == Event::Return && !matches.empty()) { pending = matches[choice]; return true; }
                if (event == Event::ArrowDown && !matches.empty()) { list->TakeFocus(); return true; }
                return false;
            });
        categories = MakeDropdown(kCategories, category, category_open, [this] { Filter(); });
        auto menu = MenuOption::Vertical();
        menu.entries = &labels;
        menu.selected = &choice;
        menu.on_enter = [this] { if (!matches.empty()) pending = matches[choice]; };
        menu.entries_option.transform = [this](const EntryState& entry) {
            auto row = text(" " + entry.label) | xflex;
            if (entry.active) row |= bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg);
            return row | reflect(list_boxes.at(static_cast<size_t>(entry.index)));
        };
        list = CatchEvent(Menu(menu), [this](Event event) {
            if (!event.is_mouse() || event.mouse().button != Mouse::Left) return false;
            for (size_t i = 0; i < list_boxes.size(); ++i) {
                if (!list_boxes[i].Contain(event.mouse().x, event.mouse().y)) continue;
                if (event.mouse().motion == Mouse::Pressed) {
                    choice = static_cast<int>(i);
                    pending = matches[i];
                }
                return true;
            }
            return false;
        });
        browse = Container::Vertical({search, categories, list});
        formats = MakeDropdown(kFormats, format, format_open, [this] { dirty = true; });
        variable = MakeDropdown(names, picked, variable_open, [this] { InsertVariable(); });
        add = MakeUtilityButton(&theme, "+ Argument", [this] { AddArgument({}, false, true); dirty = true; });
        mode = MakeUtilityButton(&theme, "Text / Expression", [this] { ToggleMode(); });
        change = MakeUtilityButton(&theme, "Change function", [this] {
            selected = nullptr;
            dirty = true;
            search->TakeFocus();
        });
        edit = Container::Vertical({
            Maybe(change, [this] { return Compact(); }), fields,
            Maybe(formats, [this] { return selected && selected->DateResult(); }),
            Maybe(add, [this] { return CanAdd(); }),
            Maybe(variable, [this] { return !arguments.empty() && names.size() > 1; }),
            Maybe(mode, [this] { return !arguments.empty(); }),
        });
        root->Add(Maybe(browse, [this] { return !Compact() || !selected; }));
        root->Add(Maybe(edit, [this] { return selected != nullptr; }));
    }

    bool Compact() const { return width < 66; }
    bool CanAdd() const { return selected && (!selected->maximum || arguments.size() < *selected->maximum); }

    Component MakeDropdown(const std::vector<std::string>& entries, int& index, bool& open,
        std::function<void()> changed) {
        DropdownOption option;
        option.checkbox.checked = &open;
        option.radiobox.entries = &entries;
        option.radiobox.selected = &index;
        option.radiobox.on_change = std::move(changed);
        option.transform = [](bool expanded, Element title, Element values) {
            return expanded ? vbox({title, values | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 7)}) : title;
        };
        return Dropdown(option);
    }

    void Filter() {
        matches.clear();
        labels.clear();
        const auto uppercase = Upper(query);
        for (const auto& function : Catalog()) {
            if (category && function.category != category &&
                !(category == 1 && function.name == "TEXT")) continue;
            if (!uppercase.empty() && function.name.find(uppercase) == function.name.npos &&
                (!function.description ||
                 Upper(std::string(function.description->description)).find(uppercase) == uppercase.npos)) continue;
            if (&function == selected) choice = static_cast<int>(matches.size());
            matches.push_back(&function);
            labels.emplace_back(function.name);
        }
        const auto exact = std::find(labels.begin(), labels.end(), uppercase);
        if (exact != labels.end()) choice = static_cast<int>(exact - labels.begin());
        choice = std::clamp(choice, 0, std::max(0, static_cast<int>(matches.size()) - 1));
        list_boxes.assign(matches.size(), {});
        pending = nullptr;
    }

    void Begin(std::string label, std::string_view input, std::vector<std::string> variables, Preview evaluate) {
        target = std::move(label);
        preview = std::move(evaluate);
        names = {"@ Variable"};
        for (auto& variable_name : variables) names.push_back("@" + variable_name + "@");
        query.clear();
        category = choice = format = picked = 0;
        category_open = format_open = variable_open = false;
        selected = pending = nullptr;
        fields->DetachAllChildren();
        arguments.clear();
        dirty = true;
        input = Trim(input);
        if (!input.empty() && input.front() == '=') {
            auto call = ParseCall(input.substr(1));
            if (call) {
                if (call->function->name == "TEXT" && call->arguments.size() == 2) {
                    auto date = ParseCall(call->arguments.front());
                    auto pattern = Unquote(call->arguments.back());
                    const auto found = pattern ? std::find(kFormats.begin() + 1, kFormats.end(), *pattern) : kFormats.end();
                    if (date && date->function->DateResult() && found != kFormats.end()) {
                        call = std::move(date);
                        format = static_cast<int>(found - kFormats.begin());
                    }
                }
                Select(*call->function, call->arguments, format);
            }
        }
        Filter();
    }

    void Select(const Function& function, const std::vector<std::string_view>& values = {}, int date_format = 0) {
        fields->DetachAllChildren();
        arguments.clear();
        selected = &function;
        format = date_format;
        format_open = variable_open = false;
        picked = 0;
        for (size_t i = 0; i < std::max(function.required, values.size()) && CanAdd(); ++i) {
            const auto value = i < values.size() ? values[i] : std::string_view{};
            const auto unquoted = Unquote(value);
            AddArgument(unquoted ? *unquoted : std::string(value),
                unquoted.has_value() || (value.empty() && TextByDefault(function.name, i)), false);
        }
        dirty = true;
    }

    void SetPending() {
        if (!pending) return;
        const auto* function = std::exchange(pending, nullptr);
        if (function == selected) {
            if (!arguments.empty()) arguments.front()->input->TakeFocus();
            return;
        }
        Select(*function);
        if (!arguments.empty()) arguments.front()->input->TakeFocus();
        else if (function->DateResult()) formats->TakeFocus();
        else if (CanAdd()) add->TakeFocus();
        else if (Compact()) change->TakeFocus();
    }

    void AddArgument(std::string value, bool text_mode, bool focus) {
        auto arg = std::make_unique<Argument>();
        arg->value = std::move(value);
        arg->text = text_mode;
        arg->cursor = static_cast<int>(arg->value.size());
        InputOption input;
        input.multiline = false;
        input.cursor_position = &arg->cursor;
        input.on_change = [this] { dirty = true; };
        input.transform = [this](InputState state) { return theme.InputTransform(std::move(state)); };
        arg->input = ClipboardController::MakeInput(&arg->value, "", std::move(input));
        fields->Add(arg->input);
        arguments.push_back(std::move(arg));
        if (focus) arguments.back()->input->TakeFocus();
    }

    Argument* CurrentArgument() const {
        const auto active = fields->ActiveChild();
        for (const auto& argument : arguments) if (argument->input == active) return argument.get();
        return arguments.empty() ? nullptr : arguments.front().get();
    }

    void ToggleMode() {
        if (auto* argument = CurrentArgument()) {
            if (argument->text && !argument->value.empty()) argument->value = Quote(argument->value);
            else if (auto text = Unquote(Trim(argument->value))) argument->value = std::move(*text);
            argument->text = !argument->text;
            argument->cursor = static_cast<int>(argument->value.size());
            argument->input->TakeFocus();
            dirty = true;
        }
    }

    void InsertVariable() {
        if (picked <= 0 || static_cast<size_t>(picked) >= names.size()) return;
        if (auto* argument = CurrentArgument()) {
            const auto& name = names[picked];
            if (argument->text) {
                argument->value = argument->value.empty() ? name : Quote(argument->value) + "&" + name;
                argument->cursor = static_cast<int>(argument->value.size());
                argument->text = false;
            } else {
                const auto position = std::min(static_cast<size_t>(std::max(0, argument->cursor)), argument->value.size());
                argument->value.insert(position, name);
                argument->cursor = static_cast<int>(position + name.size());
            }
            argument->input->TakeFocus();
            dirty = true;
        }
        picked = 0;
        variable_open = false;
    }

    void Calculate() {
        if (!dirty) return;
        dirty = false;
        formula.reset();
        result.clear();
        feedback.clear();
        error = false;
        if (!selected) return;
        auto fail = [this](std::string message) { feedback = std::move(message); error = true; };
        size_t count = arguments.size();
        while (count > selected->required && !arguments[count - 1]->text &&
               Trim(arguments[count - 1]->value).empty()) --count;
        if (selected->name == "IFS" && count % 2) { fail("Add a result for the last condition."); return; }
        std::string expression(selected->name);
        expression += '(';
        for (size_t i = 0; i < count; ++i) {
            const auto& argument = *arguments[i];
            const auto value = Trim(argument.value);
            if (i < selected->required && value.empty() && !argument.text) {
                feedback = "Enter " + selected->Label(i) + ".";
                return;
            }
            if (i) expression += ',';
            if (argument.text) expression += Quote(argument.value);
            else if (!value.empty()) {
                if (!ValidExpression("=" + std::string(value))) {
                    fail("Check " + selected->Label(i) + ".");
                    return;
                }
                expression += value;
            }
        }
        expression += ')';
        const auto call = ParseCall(expression);
        if (!call || call->arguments.size() != count) { fail("Enter one expression per argument."); return; }
        if (selected->DateResult() && format > 0)
            expression = "TEXT(" + expression + "," + Quote(kFormats[format]) + ")";
        auto candidate = "=" + expression;
        if (!ValidExpression(candidate)) { fail("Check the formula syntax."); return; }
        formula = std::move(candidate);
        if (!preview) return;
        const auto output = preview(*formula);
        if (!output.error.empty()) fail(output.error);
        else result = output.text.empty() ? "(empty)" : output.text;
    }

    Element RenderPreview(int columns) const {
        // Formulas can be a single token wider than the preview column.
        auto wrapped = [columns](const std::string& value) {
            Elements lines;
            std::string line;
            int used = 0;
            for (const auto& glyph : Utf8ToGlyphs(value)) {
                const int cells = string_width(glyph);
                if (glyph == "\n" || used + cells > columns) {
                    lines.push_back(text(line));
                    line.clear();
                    used = 0;
                    if (glyph == "\n") continue;
                }
                line += glyph;
                used += cells;
            }
            lines.push_back(text(line));
            return vbox(std::move(lines));
        };
        if (!formula) return text("Formula preview") | dim;
        const std::string label = "   Result   ";
        if (!result.empty() && formula->find_first_of("\r\n") == std::string::npos &&
            result.find_first_of("\r\n") == std::string::npos &&
            string_width(*formula) + string_width(label) + string_width(result) <= columns) {
            return hbox({text(*formula), text(label) | dim, text(result) | bold | color(theme.modal_accent)});
        }
        Elements lines = {wrapped(*formula)};
        if (!result.empty()) {
            lines.push_back(text("Result") | dim);
            lines.push_back(wrapped(result) | bold | color(theme.modal_accent));
        }
        return vbox(std::move(lines));
    }

    Element RenderEdit() const {
        if (!selected) return text("Choose a function.") | dim;
        Elements rows;
        if (Compact()) rows.push_back(change->Render());
        auto title = text(std::string(selected->name)) | bold;
        rows.push_back(title);
        if (selected->description) {
            rows.push_back(paragraph(std::string(selected->description->description)) | dim);
            rows.push_back(text(""));
            rows.push_back(text(""));
        }
        Elements editor;
        Elements arguments_rows;
        for (size_t i = 0; i < arguments.size(); ++i) {
            const auto& argument = *arguments[i];
            const auto label = selected->Label(i);
            arguments_rows.push_back(hbox({text(label) | size(WIDTH, EQUAL, Compact() ? 12 : 19),
                argument.input->Render() | xflex,
                argument.text ? text(" Text") | dim : text("")}));
        }
        if (!arguments_rows.empty()) {
            editor.push_back(vbox(std::move(arguments_rows)) | vscroll_indicator | yframe |
                size(HEIGHT, LESS_THAN, std::max(3, height - 15)));
        }
        if (selected->DateResult()) editor.push_back(hbox({text("Format  "), formats->Render()}));
        Elements tools;
        if (CanAdd()) tools.push_back(add->Render());
        if (!arguments.empty()) {
            if (names.size() > 1) tools.push_back(variable->Render());
            tools.push_back(mode->Render());
        }
        if (!tools.empty()) editor.push_back(hflow(std::move(tools)));
        const int available = width - 3 - (Compact() ? 0 : 25);
        if (available >= 70) {
            const int preview_width = (available - 3) / 2;
            rows.push_back(hbox({vbox(std::move(editor)) | xflex, text(" "), separator(), text(" "),
                RenderPreview(preview_width) | size(WIDTH, EQUAL, preview_width)}));
        } else {
            rows.push_back(vbox(std::move(editor)));
            if (formula) rows.push_back(RenderPreview(available));
        }
        return vbox(std::move(rows));
    }
};

ActionFunctionBuilder::ActionFunctionBuilder(const Theme& theme) : state_(std::make_unique<State>(theme)) {
    Add(state_->root);
}
ActionFunctionBuilder::~ActionFunctionBuilder() = default;

void ActionFunctionBuilder::Begin(std::string target, std::string_view input,
    std::vector<std::string> names, Preview preview) {
    state_->Begin(std::move(target), input, std::move(names), std::move(preview));
}

void ActionFunctionBuilder::SetSize(int width, int height) {
    state_->width = width;
    state_->height = height;
}

void ActionFunctionBuilder::FocusSearch() {
    if (state_->Compact() && state_->selected) {
        if (!state_->arguments.empty()) state_->arguments.front()->input->TakeFocus();
        else state_->change->TakeFocus();
    } else state_->search->TakeFocus();
}

bool ActionFunctionBuilder::DismissDropdown() {
    const bool open = state_->category_open || state_->format_open || state_->variable_open;
    state_->category_open = state_->format_open = state_->variable_open = false;
    return open;
}

std::optional<std::string> ActionFunctionBuilder::Formula() {
    state_->SetPending();
    state_->dirty = true;
    state_->Calculate();
    return state_->formula;
}

ftxui::Element ActionFunctionBuilder::OnRender() {
    using namespace ftxui;
    auto& state = *state_;
    state.SetPending();
    state.Calculate();
    const int list_height = std::clamp(state.height - 11, 2, 8);
    Elements rows = {text(state.target) | bold, text("")};
    if (!state.Compact() || !state.selected) {
        rows.push_back(hbox({state.search->Render() | xflex, state.categories->Render()}));
        auto browser = state.matches.empty() ? text("No matching functions.") | dim :
            state.list->Render() | vscroll_indicator | yframe | size(HEIGHT, LESS_THAN, list_height);
        rows.push_back(state.Compact() ? std::move(browser) :
            hbox({std::move(browser) | size(WIDTH, EQUAL, 23), text("  "), state.RenderEdit() | xflex}));
    } else {
        rows.push_back(state.RenderEdit());
    }
    if (!state.feedback.empty()) {
        if (!state.formula && !state.error) rows.push_back(filler());
        rows.push_back(paragraph(state.feedback) |
            color(state.error ? state.theme.button_warning : state.theme.modal_text_color));
    }
    return vbox(std::move(rows));
}

bool ActionFunctionBuilder::OnEvent(ftxui::Event event) {
    state_->SetPending();
    const bool handled = state_->root->OnEvent(std::move(event));
    state_->SetPending();
    return handled;
}

} // namespace textlt
