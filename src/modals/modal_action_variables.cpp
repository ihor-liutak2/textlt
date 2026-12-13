#include "modals/modal_action_variables.hpp"

#include <algorithm>
#include <chrono>

#include "actions/action_variable_resolver.hpp"
#include "editor/clipboard_controller.hpp"
#include "ftxui/screen/terminal.hpp"
#include "modals/action_function_builder.hpp"

namespace textlt {
namespace {

const Theme& DefaultTheme() {
    static const Theme theme;
    return theme;
}

} // namespace

class ActionVariablesModalContent : public IModalContent {
public:
    explicit ActionVariablesModalContent(const Theme* theme)
        : theme_(theme), controls_(ftxui::Container::Vertical({})),
          functions_(std::make_shared<ActionFunctionBuilder>(GetTheme())) {}

    void Begin(const actions::ActionVariables& variables, ActionVariablesModal::Submit submit) {
        original_ = variables;
        draft_ = variables;
        submit_ = std::move(submit);
        selected_ = draft_.active_option;
        target_.reset();
        last_variable_.clear();
        status_.clear();
        Rebuild();
    }

    void End() { submit_ = {}; }
    void SetMaximized(bool maximized) { maximized_ = maximized; }

    void BeginEvent(ftxui::Event& event) {
        if (event.is_mouse()) {
            if (event.mouse().motion == ftxui::Mouse::Pressed) selected_input_ = nullptr;
        } else if (event != ftxui::Event::Custom) {
            last_click_input_ = nullptr;
            if (!event.is_character() && event != ftxui::Event::Backspace &&
                event != ftxui::Event::Delete && !ClipboardController::IsPasteEvent(event)) {
                selected_input_ = nullptr;
            }
        }
    }

    bool Submit() {
        status_.clear();
        return ValidateActionVariables(draft_, status_) && submit_ && submit_(draft_, status_);
    }

    bool EditingFormula() const { return target_.has_value(); }
    bool DismissFormulaDropdown() { return functions_->DismissDropdown(); }

    void BackToVariables() {
        if (!target_) return;
        focus_override_ = target_->variable_id;
        target_.reset();
        status_.clear();
        rebuild_ = true;
    }

    void ApplyFormula() {
        if (!target_) return;
        auto formula = functions_->Formula();
        if (!formula) return;
        if (!SetFormula(draft_, *target_, *formula)) {
            status_ = "The target variable or option is no longer available.";
            return;
        }
        BackToVariables();
    }

    std::string GetTitle() override { return "Page variables"; }
    ModalSizePreference GetModalSizePreference() const override {
        const auto terminal = ftxui::Terminal::Size();
        if (maximized_) return {terminal.dimx, terminal.dimy};
        return {std::clamp(terminal.dimx - 4, 20, 128),
            std::clamp(terminal.dimy - 4, 10, 32)};
    }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    ftxui::Component GetMainComponent() override { return controls_; }
    std::string GetFooterText() const override {
        return status_.empty() ? "Use = for formulas and ' for literal text." : status_;
    }
    bool FooterTextAboveButtons() const override { return true; }

    ftxui::Element Render() override {
        using namespace ftxui;
        EnsureControls();
        const Theme& theme = GetTheme();
        auto tabs = hbox({variables_tab_->Render(), text(" "), functions_tab_->Render()});
        if (EditingFormula()) {
            const auto size = GetModalSizePreference();
            functions_->SetSize(size.width, size.height);
            return vbox({std::move(tabs), text(""), functions_->Render() | yflex}) | color(theme.modal_text_color);
        }
        if (!results_) {
            auto preview = draft_;
            RenameActionVariableFormulas(preview, GetActionVariableRenames(original_, draft_));
            results_ = std::make_unique<actions::ActionVariableResolver>(preview, selected_);
        }
        auto render_buttons = [](const auto& buttons) {
            Elements elements;
            for (const auto& button : buttons) {
                elements.push_back(hbox({button->Render(), text("  ")}));
            }
            return hflow(std::move(elements));
        };
        Elements options = {render_buttons(option_buttons_) | xflex};
        if (option_name_) options.push_back(remove_option_->Render());
        Elements body = {std::move(tabs), text(""), hbox(std::move(options)), text("")};
        Elements option_header;
        if (option_name_) {
            option_header = {text("Option name "), option_name_->Render() | size(WIDTH, EQUAL, 16),
                filler()};
        } else {
            option_header = {text("Default") | bold, filler()};
        }
        option_header.push_back(add_variable_->Render());
        body.push_back(hbox(std::move(option_header)));
        const int text_width = std::max(9, GetModalSizePreference().width - 21);
        auto columns = [text_width](Element function, Element name, Element input, Element result, Element control) {
            const int name_width = text_width >= 32 ? std::max(12, text_width / 4) : text_width / 4;
            const int input_width = text_width / 2;
            return hbox({std::move(function) | size(WIDTH, EQUAL, 7),
                std::move(name) | size(WIDTH, EQUAL, name_width), separator(),
                std::move(input) | size(WIDTH, EQUAL, input_width), separator(),
                std::move(result) | size(WIDTH, EQUAL, text_width - name_width - input_width),
                std::move(control)});
        };
        body.push_back(columns(text(""), text("Variable") | bold, text("Value or formula") | bold,
            text("Result") | bold, text("")));
        body.push_back(separator());
        for (size_t i = 0; i < rows_.size(); ++i) {
            const auto& variable = draft_.definitions[i];
            const auto& row = rows_[i];
            const auto* result = results_->Find(variable.name);
            auto name = row.name ? row.name->Render() : paragraph(variable.name);
            auto input = row.input ? row.input->Render() : paragraph(
                variable.input.empty() ? "Inherited (empty)" : "Inherited: " + variable.input) | dim;
            auto output = paragraph(result ? (result->error.empty() ? result->text : result->error) : "");
            if (result && !result->error.empty()) output |= color(theme.button_warning);
            body.push_back(columns(row.function->Render(), std::move(name), std::move(input),
                std::move(output), row.action->Render()));
        }
        if (rows_.empty()) body.push_back(text("Add a variable to use @name@ in an Action.") | dim);
        return vbox(std::move(body)) | color(theme.modal_text_color);
    }

    void EnsureControls() {
        if (!rebuild_) return;
        Rebuild();
        if (EditingFormula()) {
            functions_->FocusSearch();
        } else if (focus_new_option_ && option_name_) {
            option_name_->TakeFocus();
        } else if (focus_new_variable_ && !rows_.empty() && rows_.back().name) {
            rows_.back().name->TakeFocus();
        } else if (!focus_override_.empty()) {
            for (size_t i = 0; i < rows_.size(); ++i) {
                if (draft_.definitions[i].id != focus_override_) continue;
                (rows_[i].input ? rows_[i].input : rows_[i].function)->TakeFocus();
            }
        }
        focus_new_option_ = false;
        focus_new_variable_ = false;
        focus_override_.clear();
    }

private:
    struct FormulaTarget {
        std::string option_id;
        std::string variable_id;
    };

    struct Row {
        ftxui::Component function;
        ftxui::Component name;
        ftxui::Component input;
        ftxui::Component action;
    };

    const Theme& GetTheme() const { return theme_ ? *theme_ : DefaultTheme(); }

    static bool SetFormula(actions::ActionVariables& variables, const FormulaTarget& target,
        std::string_view formula) {
        const auto entry = std::find_if(variables.definitions.begin(), variables.definitions.end(),
            [&](const auto& variable) { return variable.id == target.variable_id; });
        if (entry == variables.definitions.end()) return false;
        if (target.option_id == actions::kDefaultActionOption) {
            entry->input = formula;
            return true;
        }
        const auto option = std::find_if(variables.options.begin(), variables.options.end(),
            [&](const auto& candidate) { return candidate.id == target.option_id; });
        if (option == variables.options.end()) return false;
        option->overrides[entry->id] = formula;
        return true;
    }

    void OpenFunctions(const std::string& id) {
        const auto variable = std::find_if(draft_.definitions.begin(), draft_.definitions.end(),
            [&](const auto& definition) { return definition.id == id; });
        if (variable == draft_.definitions.end()) return;
        last_variable_ = id;
        target_ = FormulaTarget{selected_, id};
        const auto* option = SelectedOption();
        const auto* input = &variable->input;
        if (option) {
            const auto override = option->overrides.find(id);
            if (override != option->overrides.end()) input = &override->second;
        }
        std::vector<std::string> names;
        for (const auto& definition : draft_.definitions) {
            if (definition.id != id && actions::ValidActionVariableName(definition.name))
                names.push_back(definition.name);
        }
        const auto size = GetModalSizePreference();
        functions_->SetSize(size.width, size.height);
        functions_->Begin((option ? option->name : "Default") + " / " +
                (variable->name.empty() ? "Unnamed variable" : variable->name), *input, std::move(names),
            [this, target = *target_, name = variable->name](std::string_view formula) {
                auto scratch = draft_;
                if (!SetFormula(scratch, target, formula)) return actions::ActionVariableResult{};
                RenameActionVariableFormulas(scratch, GetActionVariableRenames(original_, draft_));
                actions::ActionVariableResolver resolver(scratch, target.option_id);
                const auto* result = resolver.Find(name);
                return result ? *result : actions::ActionVariableResult{};
            });
        status_.clear();
        rebuild_ = true;
    }

    ftxui::Component MakeButton(std::string label, std::function<void()> callback) {
        auto option = ftxui::ButtonOption::Simple();
        option.transform = [this](const ftxui::EntryState& state) {
            auto spec = ButtonSpecFromLabel(state.label, ButtonRole::Utility,
                ButtonVariant::Minimal, ButtonSize::Compact);
            return RenderButton(GetTheme(), spec, state.focused);
        };
        return ftxui::Button(std::move(label), std::move(callback), std::move(option));
    }

    ftxui::Component MakeInput(std::string& input, const char* placeholder) {
        ftxui::InputOption option;
        option.multiline = false;
        option.on_change = [this] { results_.reset(); status_.clear(); };
        option.transform = [this, &input](ftxui::InputState state) {
            if (selected_input_ == &input && !input.empty()) {
                state.element |= ftxui::inverted;
            }
            return GetTheme().InputTransform(std::move(state));
        };
        auto field = ftxui::Input(&input, placeholder, std::move(option));
        auto selectable = ftxui::CatchEvent(field, [this, field, &input](ftxui::Event event) {
            using namespace ftxui;
            if (event.is_mouse() && event.mouse().button == Mouse::Left &&
                event.mouse().motion == Mouse::Pressed) {
                if (!field->OnEvent(event)) return false;
                const auto now = std::chrono::steady_clock::now();
                const bool twice = last_click_input_ == &input &&
                    now - last_click_ <= std::chrono::milliseconds(500);
                last_click_ = now;
                last_click_input_ = twice ? nullptr : &input;
                if (twice) selected_input_ = &input;
                return true;
            }
            if (selected_input_ != &input) return false;
            const bool erase = event == Event::Backspace || event == Event::Delete;
            if (!erase && !event.is_character()) return false;
            selected_input_ = nullptr;
            input.clear();
            results_.reset();
            status_.clear();
            return erase;
        });
        // Normalize paste into a character event before replacing the selection.
        return ClipboardController::WithPaste(std::move(selectable), false);
    }

    actions::ActionVariableOption* SelectedOption() {
        const auto found = std::find_if(draft_.options.begin(), draft_.options.end(),
            [this](const auto& option) { return option.id == selected_; });
        return found == draft_.options.end() ? nullptr : &*found;
    }

    void AddOption() {
        if (draft_.options.size() + 1 >= actions::kMaxActionVariableOptions) {
            status_ = "A page can have up to six options including Default.";
            return;
        }
        selected_ = actions::GenerateActionId();
        size_t number = 1;
        std::string name;
        do {
            name = "Option " + std::to_string(number++);
        } while (std::any_of(draft_.options.begin(), draft_.options.end(),
            [&](const auto& option) { return option.name == name; }));
        draft_.options.push_back({selected_, std::move(name), {}});
        focus_new_option_ = true;
        rebuild_ = true;
    }

    void Rebuild() {
        selected_input_ = nullptr;
        last_click_input_ = nullptr;
        using namespace ftxui;
        rebuild_ = false;
        results_.reset();
        controls_->DetachAllChildren();
        option_buttons_.clear();
        rows_.clear();
        option_name_.reset();
        remove_option_.reset();

        auto tab = [this](std::string label, bool selected, std::function<void()> show) {
            auto spec = ButtonSpecFromLabel(std::move(label), ButtonRole::Tab,
                ButtonVariant::Minimal, ButtonSize::Compact);
            spec.selected = selected;
            return textlt::MakeButton(theme_, std::move(spec), std::move(show));
        };
        variables_tab_ = tab("Variables", !EditingFormula(), [this] { BackToVariables(); });
        functions_tab_ = tab("Functions", EditingFormula(), [this] {
            if (EditingFormula()) return;
            if (draft_.definitions.empty()) {
                status_ = "Add a variable before choosing a function.";
                return;
            }
            const auto last = std::find_if(draft_.definitions.begin(), draft_.definitions.end(),
                [this](const auto& variable) { return variable.id == last_variable_; });
            OpenFunctions(last == draft_.definitions.end() ? draft_.definitions.front().id : last->id);
        });
        controls_->Add(variables_tab_);
        controls_->Add(functions_tab_);
        if (EditingFormula()) {
            controls_->Add(functions_);
            return;
        }

        auto add_option_button = [&](const std::string& id, const std::string* name) {
            auto style = ftxui::ButtonOption::Simple();
            style.transform = [this, id, name](const ftxui::EntryState& state) {
                const std::string label = !name ? "Default" : name->empty() ? "Unnamed option" : *name;
                auto spec = ButtonSpecFromLabel(label, ButtonRole::Tab,
                    ButtonVariant::Minimal, ButtonSize::Compact);
                spec.selected = id == selected_;
                return RenderButton(GetTheme(), spec, state.focused);
            };
            option_buttons_.push_back(ftxui::Button("Option", [this, id] {
                selected_ = id;
                status_.clear();
                rebuild_ = true;
            }, std::move(style)));
        };
        add_option_button(actions::kDefaultActionOption, nullptr);
        for (const auto& option : draft_.options) add_option_button(option.id, &option.name);
        option_buttons_.push_back(MakeButton("+ Option", [this] { AddOption(); }));
        for (const auto& button : option_buttons_) controls_->Add(button);

        auto* option = SelectedOption();
        if (option) {
            option_name_ = MakeInput(option->name, "Option name");
            remove_option_ = MakeButton("Remove option", [this] {
                draft_.options.erase(std::remove_if(draft_.options.begin(), draft_.options.end(),
                    [this](const auto& entry) { return entry.id == selected_; }), draft_.options.end());
                if (draft_.active_option == selected_) draft_.active_option = actions::kDefaultActionOption;
                selected_ = actions::kDefaultActionOption;
                rebuild_ = true;
            });
            controls_->Add(remove_option_);
            controls_->Add(option_name_);
        }
        add_variable_ = MakeButton("+ Variable", [this] {
            draft_.definitions.push_back({actions::GenerateActionId(), {}, {}});
            selected_ = actions::kDefaultActionOption;
            focus_new_variable_ = true;
            rebuild_ = true;
        });
        controls_->Add(add_variable_);

        for (auto& variable : draft_.definitions) {
            Row row;
            const auto id = variable.id;
            row.function = MakeButton("f(x)", [this, id] { OpenFunctions(id); });
            if (!option) {
                row.name = MakeInput(variable.name, "Name");
                row.input = MakeInput(variable.input, "Value or formula");
                row.action = MakeButton("Remove", [this, id] {
                    draft_.definitions.erase(std::remove_if(draft_.definitions.begin(), draft_.definitions.end(),
                        [&](const auto& entry) { return entry.id == id; }), draft_.definitions.end());
                    for (auto& set : draft_.options) set.overrides.erase(id);
                    rebuild_ = true;
                });
            } else {
                auto entry = option->overrides.find(id);
                if (entry != option->overrides.end()) row.input = MakeInput(entry->second, "Empty value");
                row.action = MakeButton(row.input ? "Inherit" : "Override",
                    [this, option, id, input = variable.input] {
                        if (!option->overrides.erase(id)) {
                            option->overrides.emplace(id, input);
                            focus_override_ = id;
                        }
                        rebuild_ = true;
                    });
            }
            controls_->Add(row.function);
            if (row.name) controls_->Add(row.name);
            if (row.input) controls_->Add(row.input);
            controls_->Add(row.action);
            rows_.push_back(std::move(row));
        }
    }

    const Theme* theme_;
    const std::string* selected_input_ = nullptr;
    const std::string* last_click_input_ = nullptr;
    std::chrono::steady_clock::time_point last_click_;
    bool maximized_ = false;
    actions::ActionVariables original_;
    actions::ActionVariables draft_;
    ActionVariablesModal::Submit submit_;
    std::string selected_;
    std::string status_;
    bool rebuild_ = false;
    bool focus_new_option_ = false;
    bool focus_new_variable_ = false;
    std::string focus_override_;
    std::unique_ptr<actions::ActionVariableResolver> results_;
    ftxui::Component controls_;
    std::shared_ptr<ActionFunctionBuilder> functions_;
    std::optional<FormulaTarget> target_;
    std::string last_variable_;
    ftxui::Component variables_tab_, functions_tab_;
    std::vector<ftxui::Component> option_buttons_;
    ftxui::Component option_name_;
    ftxui::Component remove_option_;
    ftxui::Component add_variable_;
    std::vector<Row> rows_;
};

ActionVariablesModal::ActionVariablesModal(const Theme* theme) {
    content_ = std::make_shared<ActionVariablesModalContent>(theme);
    modal_ = std::make_shared<ModalWindow>(content_, theme, [this] { Close(); });
    modal_->SetMaximizeEnabled(true);
    modal_->SetFooterSeparatorVisible(false);
    view_ = ftxui::Renderer(modal_, [this] {
        content_->SetMaximized(modal_->IsMaximized());
        SyncFooter();
        return modal_->Render();
    });
    SyncFooter();
}

void ActionVariablesModal::SyncFooter() {
    const bool functions = content_->EditingFormula();
    if (formula_footer_ == functions) return;
    formula_footer_ = functions;
    if (functions) {
        modal_->SetFooterButtons({
            {"Back", [this] { content_->BackToVariables(); }, ButtonRole::Cancel},
            {"Apply Formula", [this] { content_->ApplyFormula(); }, ButtonRole::Primary},
        }, 0, true);
        return;
    }
    modal_->SetFooterButtons({
        {"Cancel", [this] { Close(); }, ButtonRole::Cancel},
        {"Save (Ctrl+S)", [this] { if (content_->Submit()) Close(); }, ButtonRole::Primary},
    }, 0, true);
}

void ActionVariablesModal::Open(const actions::ActionVariables& variables, Submit submit) {
    content_->Begin(variables, std::move(submit));
    open_ = true;
    modal_->TakeFocus();
    content_->GetMainComponent()->TakeFocus();
}

void ActionVariablesModal::Close() {
    open_ = false;
    content_->End();
}

bool ActionVariablesModal::OnEvent(ftxui::Event event) {
    if (!open_) return false;
    content_->EnsureControls();
    content_->BeginEvent(event);
    SyncFooter();
    if (event == ftxui::Event::Escape && content_->EditingFormula()) {
        if (!content_->DismissFormulaDropdown()) content_->BackToVariables();
        return true;
    }
    if (event == ftxui::Event::CtrlS) {
        if (content_->EditingFormula()) content_->ApplyFormula();
        else if (content_->Submit()) Close();
        return true;
    }
    modal_->OnEvent(std::move(event));
    return true;
}

} // namespace textlt
