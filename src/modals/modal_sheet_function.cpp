#include "modals/modal_sheet_function.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "ftxui/screen/terminal.hpp"
#include "modals/modal_window.hpp"
#include "sheet/function_descriptions.hpp"

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "c_api/formulon_c.h"
#include "sheet/formulon_workbook.hpp"
#endif

namespace textlt {
namespace {

struct Function {
    std::string_view name;
    std::string_view category = "Other";
    std::string_view description;
    std::initializer_list<std::string_view> arguments;
    size_t required;
    std::optional<size_t> maximum;
    std::string_view availability_note;
    bool available;

    std::string ArgumentLabel(size_t index) const {
        return index < arguments.size() ? std::string(arguments.begin()[index])
            : "Argument " + std::to_string(index + 1);
    }
};

const std::vector<Function>& FunctionCatalog() {
    static const auto functions = [] {
        std::vector<Function> result;
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
        size_t count = 0;
        RequireFormulon(fm_get_function_count(&count), "Read the function catalog");
        result.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const char* name = nullptr;
            RequireFormulon(fm_get_function_name_at(i, &name), "Read a function name");
            fm_function_metadata_info_t info{};
            info.struct_size = sizeof(info);
            int32_t present = 0;
            RequireFormulon(fm_get_function_metadata(name, &present, &info), "Read function metadata");
            if (!present) continue;

            Function function{};
            function.name = name;
            function.required = info.min_arity;
            if (info.has_max_arity) function.maximum = info.max_arity;
            function.available = info.availability != FM_FUNCTION_AVAILABILITY_UNAVAILABLE_STUB;
            if (!function.available) {
                function.availability_note = "Unavailable in Formulon.";
            } else if (info.availability == FM_FUNCTION_AVAILABILITY_ENVIRONMENT_BOUND) {
                function.availability_note = "Results depend on the environment.";
            }
            const auto& descriptions = sheet_resources::kFunctionDescriptions;
            const auto metadata = std::find_if(std::begin(descriptions), std::end(descriptions),
                [&](const auto& entry) { return entry.name == function.name; });
            if (metadata != std::end(descriptions)) {
                function.category = metadata->category;
                function.description = metadata->description;
                function.arguments = metadata->arguments;
            }
            result.push_back(function);
        }
#endif
        return result;
    }();
    return functions;
}

bool IsBlank(std::string_view argument) {
    return argument.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

} // namespace

using namespace ftxui;

class SheetFunctionContent : public IModalContent {
public:
    SheetFunctionContent(const Theme& theme, const std::function<void()>& close, std::function<void()> pick)
        : theme_(theme), pick_(std::move(pick)), close_(close) {
        InputOption search_options;
        search_options.multiline = false;
        search_options.on_change = [this] { UpdateSearch(); };
        search_ = ClipboardController::MakeInput(&query_, "Search functions", search_options);
        search_ = CatchEvent(search_, [this](const Event& event) {
            if (event != Event::Return && event != Event::ArrowDown) return false;
            UpdateSearch();
            if (event == Event::Return) {
                OpenArguments();
                return true;
            }
            if (!Selected()) return false;
            list_->TakeFocus();
            return true;
        });

        DropdownOption category_options;
        category_options.checkbox.checked = &category_open_;
        category_options.radiobox.entries = &categories_;
        category_options.radiobox.selected = &category_index_;
        category_options.radiobox.focused_entry = &category_focus_;
        category_options.radiobox.on_change = [this] { Filter(); };
        category_options.transform = [](bool open, Element title, Element choices) {
            return open ? vbox({title, choices | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 8)}) : title;
        };
        category_ = CatchEvent(Dropdown(category_options), [this](const Event& event) {
            if (!category_open_ || (event != Event::ArrowUp && event != Event::ArrowDown)) return false;
            const int step = event == Event::ArrowUp ? -1 : 1;
            category_index_ = category_focus_ = std::clamp(category_index_ + step, 0,
                static_cast<int>(categories_.size()) - 1);
            Filter();
            return true;
        });

        MenuOption list_options = MenuOption::Vertical();
        list_options.entries = &names_;
        list_options.selected = &function_index_;
        list_options.focused_entry = &list_focus_;
        list_options.on_enter = [this] { OpenArguments(); };
        list_options.entries_option.transform = [&theme](const EntryState& state) {
            auto name = text(" " + state.label + " ") | xflex;
            if (state.active) {
                return name | color(theme.modal_selected_item_fg) | bgcolor(theme.modal_selected_item_bg)
                    | (state.focused ? bold : nothing);
            }
            return name | color(theme.modal_text_color);
        };
        list_ = Menu(list_options);

        auto next_options = MakeButtonOption(&theme, RoleButtonSpec(ButtonRole::Primary, "Next"),
            [this] { OpenArguments(); });
        next_options.transform = [this](const EntryState& state) {
            auto spec = RoleButtonSpec(ButtonRole::Primary, "Next");
            spec.enabled = Selected() && Selected()->available;
            return RenderButton(theme_, spec, state.focused);
        };
        next_ = Button(next_options);
        back_ = MakeNavigationButton(&theme, "Back", [this] { ShowBrowser(); });
        insert_button_ = MakePrimaryButton(&theme, "Insert", [this] { InsertFunction(); });
        cancel_browse_ = MakeCancelButton(&theme, close_, "Cancel");
        cancel_arguments_ = MakeCancelButton(&theme, close_, "Cancel");
        add_argument_ = MakeUtilityButton(&theme, "Add argument", [this] { AddArgument(true); });
        fields_ = Container::Vertical({});
        const auto browse_buttons = Container::Horizontal({cancel_browse_, next_});
        const auto argument_buttons = Container::Horizontal({back_, cancel_arguments_, insert_button_});
        auto pages = Container::Tab({
            Container::Vertical({search_, category_, list_, browse_buttons}),
            Container::Vertical({fields_, Maybe(add_argument_, [this] { return CanAddArgument(); }), argument_buttons}),
        }, &step_);
        controls_ = CatchEvent(pages, [this](const Event& event) {
            if (event != Event::Tab && event != Event::TabReverse) return false;
            CycleFocus(event == Event::TabReverse);
            return true;
        });
    }

    void Open(std::string address, const std::vector<std::string>& recent, SheetFunctionModal::Insert insert) {
        address_ = std::move(address);
        recent_ = recent;
        insert_ = std::move(insert);
        query_.clear();
        category_index_ = category_focus_ = 0;
        category_open_ = false;
        categories_ = {"Recently Used", "All Functions"};
        std::vector<std::string> categories;
        for (const auto& function : FunctionCatalog()) {
            if (std::find(categories.begin(), categories.end(), function.category) == categories.end()) {
                categories.emplace_back(function.category);
            }
        }
        std::sort(categories.begin(), categories.end());
        categories_.insert(categories_.end(), categories.begin(), categories.end());
        Filter();
        ShowBrowser();
        search_->TakeFocus();
    }

    void Close() { insert_ = {}; }
    bool IsPickingRange() const { return pick_index_.has_value(); }

    void FinishRangePick(std::optional<std::string> range) {
        auto& argument = *arguments_.at(*pick_index_);
        if (range) {
            argument.value = std::move(*range);
            error_.clear();
        }
        pick_index_.reset();
        argument.input->TakeFocus();
    }

    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Insert Function"; }
    ModalSizePreference GetModalSizePreference() const override {
        const auto terminal = Terminal::Size();
        return {std::min(74, terminal.dimx), std::min(21, terminal.dimy)};
    }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }

    Element Render() override {
        return hbox({text("  "), step_ == 0 ? RenderBrowser() : RenderArguments(), text("  ")});
    }

private:
    struct Argument {
        std::string value;
        Component input;
        Component pick;
    };

    const Function* Selected() const {
        return function_index_ >= 0 && static_cast<size_t>(function_index_) < matches_.size()
            ? matches_[function_index_] : nullptr;
    }

    void CycleFocus(bool reverse) {
        std::vector<Component> controls;
        if (step_ == 0) {
            controls = {search_, category_};
            if (Selected()) controls.push_back(list_);
            controls.push_back(cancel_browse_);
            if (Selected() && Selected()->available) controls.push_back(next_);
            category_open_ = false;
        } else {
            for (const auto& argument : arguments_) {
                controls.push_back(argument->input);
                controls.push_back(argument->pick);
            }
            if (CanAddArgument()) controls.push_back(add_argument_);
            controls.insert(controls.end(), {back_, cancel_arguments_, insert_button_});
        }
        const auto active = std::find_if(controls.begin(), controls.end(),
            [](const auto& control) { return control->Focused(); });
        const auto index = static_cast<size_t>(active - controls.begin());
        const auto next = (index + (reverse ? controls.size() - 1 : 1)) % controls.size();
        controls[next]->TakeFocus();
    }

    void UpdateSearch() {
        if (category_index_ == 0 && !query_.empty()) category_index_ = category_focus_ = 1;
        Filter();
    }

    void Filter() {
        const auto& catalog = FunctionCatalog();
        std::string search = query_;
        std::transform(search.begin(), search.end(), search.begin(),
            [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        matches_.clear();
        names_.clear();
        if (category_index_ == 0) {
            for (const auto& name : recent_) {
                const auto entry = std::lower_bound(catalog.begin(), catalog.end(), name,
                    [](const auto& function, const auto& key) { return function.name < key; });
                if (entry != catalog.end() && entry->name == name &&
                    entry->name.find(search) != std::string_view::npos) {
                    matches_.push_back(&*entry);
                }
            }
        } else {
            for (const auto& function : catalog) {
                if ((category_index_ <= 1 || function.category == categories_[category_index_]) &&
                    function.name.find(search) != std::string_view::npos) {
                    matches_.push_back(&function);
                }
            }
            if (!search.empty()) {
                const auto rank = [&](const Function* function) {
                    return function->name == search ? 0 : function->name.find(search) == 0 ? 1 : 2;
                };
                std::stable_sort(matches_.begin(), matches_.end(),
                    [&](const auto* left, const auto* right) { return rank(left) < rank(right); });
            }
        }
        for (const auto* match : matches_) names_.emplace_back(match->name);
        function_index_ = list_focus_ = 0;
    }

    void ShowBrowser() {
        step_ = 0;
        error_.clear();
        if (Selected()) list_->TakeFocus();
        else search_->TakeFocus();
    }

    void OpenArguments() {
        if (!Selected() || !Selected()->available) return;
        function_ = Selected();
        step_ = 1;
        error_.clear();
        fields_->DetachAllChildren();
        arguments_.clear();
        for (size_t index = 0; index < function_->required; ++index) AddArgument(false);
        if (CanAddArgument()) AddArgument(false);
        if (arguments_.empty()) insert_button_->TakeFocus();
        else arguments_.front()->input->TakeFocus();
    }

    bool CanAddArgument() const {
        return function_ && (!function_->maximum || arguments_.size() < *function_->maximum);
    }

    void AddArgument(bool focus) {
        const size_t index = arguments_.size();
        auto argument = std::make_unique<Argument>();
        InputOption options;
        options.multiline = false;
        options.on_change = [this] { error_.clear(); };
        argument->input = ClipboardController::MakeInput(&argument->value,
            index < function_->required ? "Required" : "Optional", options);
        argument->pick = MakeUtilityButton(&theme_, "Pick cells", [this, index] {
            pick_index_ = index;
            pick_();
        });
        fields_->Add(Container::Horizontal({argument->input, argument->pick}));
        arguments_.push_back(std::move(argument));
        if (focus) arguments_.back()->input->TakeFocus();
    }

    void InsertFunction() {
        size_t count = arguments_.size();
        for (size_t i = 0; i < function_->required; ++i) {
            if (IsBlank(arguments_[i]->value)) {
                error_ = "Enter a value for " + function_->ArgumentLabel(i) + ".";
                arguments_[i]->input->TakeFocus();
                return;
            }
        }
        while (count > function_->required && IsBlank(arguments_[count - 1]->value)) --count;

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
        const char* canonical = nullptr;
        for (size_t i = 0; i < count; ++i) {
            const auto& argument = arguments_[i]->value;
            if (IsBlank(argument)) continue;
            const std::string formula = "=" + argument;
            if (fm_canonicalize_formula(formula.c_str(), "win-365-en_US", nullptr, &canonical) != FM_STATUS_OK) {
                error_ = "Enter one expression for " + function_->ArgumentLabel(i) + ".";
                if (const char* detail = fm_get_last_error_message()) error_ += " " + std::string(detail);
                arguments_[i]->input->TakeFocus();
                return;
            }
        }
#endif
        std::string expression(function_->name);
        expression += '(';
        for (size_t i = 0; i < count; ++i) {
            if (i) expression += ',';
            if (!IsBlank(arguments_[i]->value)) expression += arguments_[i]->value;
        }
        expression += ')';
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
        const std::string formula = "=" + expression;
        const auto status = fm_canonicalize_formula(formula.c_str(), "win-365-en_US", nullptr, &canonical);
        if (status != FM_STATUS_OK) {
            error_ = "Check the argument syntax.";
            if (const char* detail = fm_get_last_error_message()) error_ += " " + std::string(detail);
            return;
        }
        // Formula entry checks built-in arity more strictly than canonicalization.
        // Use a scratch sheet in manual mode so validation does not evaluate the formula.
        try {
            FormulonWorkbook scratch;
            RequireFormulon(fm_workbook_set_calc_mode(scratch.Get(), FM_CALC_MODE_MANUAL), "Set validation calculation mode");
            if (fm_sheet_set_formula(scratch.Get(), 0, 0, 0, formula.c_str()) != FM_STATUS_OK) {
                fm_parse_error_info_t diagnostic{};
                diagnostic.struct_size = sizeof(diagnostic);
                int32_t present = 0;
                fm_get_last_parse_error(&present, &diagnostic);
                if (present && diagnostic.code == FM_PARSE_ERROR_CODE_ENTRY_WRONG_ARITY) {
                    error_ = "Check the number of arguments in the formula.";
                    return;
                }
            }
        } catch (const std::exception& error) {
            error_ = error.what();
            return;
        }
#endif
        if (insert_(std::string(function_->name), std::move(expression))) close_();
        else error_ = "The target cell is unavailable for formulas.";
    }

    Element RenderBrowser() {
        const auto* selected = Selected();
        Element results;
        if (!selected) {
            const bool empty_recent = category_index_ == 0 && query_.empty();
            results = vbox({paragraph(empty_recent ? "Your recent functions will appear here."
                : "No functions match your search.") | dim,
                empty_recent ? paragraph("Search by name or choose a category.") : emptyElement()});
        } else {
            auto details = vbox({text(std::string(selected->name)) | bold,
                text(std::string(selected->category)) | dim, text(""),
                paragraph(std::string(selected->description)),
                paragraph(std::string(selected->availability_note)) | dim});
            const int list_width = std::clamp(GetModalSizePreference().width / 3, 12, 25);
            results = hbox({list_->Render() | vscroll_indicator | frame | size(WIDTH, EQUAL, list_width),
                text("  "), details | xflex});
        }

        return vbox({
            text(""),
            hbox({text("Search") | dim | size(WIDTH, EQUAL, 10), search_->Render() | xflex}),
            hbox({text("Category") | dim | size(WIDTH, EQUAL, 10), category_->Render() | xflex}),
            text(""),
            results | flex,
            text(""),
            hbox({text("Cell " + address_) | dim, filler(), cancel_browse_->Render(), text(" "), next_->Render()}),
            text(""),
        }) | xflex;
    }

    Element RenderArguments() {
        Elements rows;
        const int label_width = std::clamp(GetModalSizePreference().width / 3, 10, 23);
        for (size_t i = 0; i < arguments_.size(); ++i) {
            auto label = text(function_->ArgumentLabel(i)) | size(WIDTH, EQUAL, label_width);
            if (i >= function_->required) label = label | dim;
            rows.push_back(hbox({label, arguments_[i]->input->Render() | xflex,
                text("  "), arguments_[i]->pick->Render()}));
        }
        if (CanAddArgument()) rows.push_back(hbox({text(std::string(label_width, ' ')), add_argument_->Render()}));
        return vbox({
            text(""),
            hbox({text(std::string(function_->name)) | bold, filler(), text("Cell " + address_) | dim}),
            paragraph(std::string(function_->description)),
            text(""),
            (arguments_.empty() ? text("This function takes no arguments.") : vbox(std::move(rows))) |
                vscroll_indicator | frame | flex,
            paragraph(error_.empty() && !arguments_.empty() ? "Use quotes for text, such as \"Paid\"." : error_) |
                (error_.empty() ? dim : color(theme_.modal_accent)),
            hbox({back_->Render(), filler(), cancel_arguments_->Render(), text(" "), insert_button_->Render()}),
            text(""),
        }) | xflex;
    }

    const Theme& theme_;
    std::function<void()> pick_;
    std::function<void()> close_;
    SheetFunctionModal::Insert insert_;
    std::string address_, query_, error_;
    std::vector<std::string> recent_, categories_, names_;
    std::vector<const Function*> matches_;
    std::vector<std::unique_ptr<Argument>> arguments_;
    const Function* function_ = nullptr;
    std::optional<size_t> pick_index_;
    int step_ = 0, category_index_ = 0, category_focus_ = 0, function_index_ = 0, list_focus_ = 0;
    bool category_open_ = false;
    Component search_, category_, list_, fields_, controls_;
    Component next_, back_, insert_button_, cancel_browse_, cancel_arguments_, add_argument_;
};

SheetFunctionModal::SheetFunctionModal(const Theme& theme, std::function<void()> close, std::function<void()> pick)
    : content_(std::make_shared<SheetFunctionContent>(theme, close, std::move(pick))),
      window_(Make<ModalWindow>(content_, &theme, std::move(close))) {
    window_->SetFooterVisible(false);
    window_->SetBodyFrameScrolling(false);
}

Component SheetFunctionModal::View() const { return window_; }

void SheetFunctionModal::Open(std::string address, const std::vector<std::string>& recent, Insert insert) {
    content_->Open(std::move(address), recent, std::move(insert));
    open_ = true;
}

void SheetFunctionModal::Close() {
    open_ = false;
    content_->Close();
}

void SheetFunctionModal::FinishRangePick(std::optional<std::string> range) {
    content_->FinishRangePick(std::move(range));
}

bool SheetFunctionModal::IsPickingRange() const { return open_ && content_->IsPickingRange(); }

} // namespace textlt
