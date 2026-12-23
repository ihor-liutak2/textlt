#include "modals/modal_cell_visuals.hpp"
#include "modals/modal_window.hpp"
#include <algorithm>
#include <cmath>
#include "editor/clipboard_controller.hpp"

namespace textlt {
using namespace ftxui;
namespace {
const std::vector<std::string> kinds{"Formula", "Value", "Scale", "Bars", "Icons", "Top/bottom", "Duplicates"};
int Choice(int type) { return type == 16 ? 6 : type >= 0 && type <= 5 ? type : 7; }
}

class VisualContent : public IModalContent {
public:
    explicit VisualContent(const Theme& theme) : theme_(theme) {
        auto menu = MenuOption::Vertical();
        menu.on_change = [this] { Select(); };
        Add(Menu(&labels_, &selected_, menu) | Renderer([](Element e) {
            return e | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 4);
        }), [this] { return !s_.spark; });
        Add(Toggle(kinds, &choice_), [this] { return !s_.spark && !s_.index; });
        Add(Toggle(std::vector<std::string>{"Line", "Column", "Win/Loss"}, &s_.type), [this] { return s_.spark; });
        Field("Range", s_.range, "A1:A10", [this] { return !s_.multiple; });
        Field("Destination", s_.destination, "B1", [this] { return s_.spark; });
        Add(Checkbox("Point markers", &s_.markers), [this] { return s_.spark && !s_.type; });
        Add(Checkbox("Show zero axis", &s_.axis), [this] { return s_.spark; });
        Field("Axis minimum", s_.minimum, "Auto", [this] { return s_.spark && s_.type != 2; });
        Field("Axis maximum", s_.maximum, "Auto", [this] { return s_.spark && s_.type != 2; });
        Add(Toggle(std::vector<std::string>{"Between","Outside","=","<>","<","<=",">",">="}, &s_.op),
            [this] { return Rule(1); });
        Field("Value / formula", s_.first, "10 or =A1>10", [this] { return Rule(0) || Rule(1); });
        Field("Second value", s_.second, "20", [this] { return Rule(1) && s_.op <= 1; });
        Field("Rank", s_.rank, "10", [this] { return Rule(5); });
        Add(Checkbox("Bottom values", &s_.bottom), [this] { return Rule(5); });
        Add(Toggle(std::vector<std::string>{"Arrows", "Symbols"}, &s_.icons),
            [this] { return Rule(4) && s_.icons < 2; });
        Add(Checkbox("Reverse order", &s_.reverse), [this] { return Rule(4); });
        ColorField("Color RGB", s_.rgb, [this] { return !Rule(4) && !Rule(7); });
        ColorField("Low / negative", s_.accent, [this] { return Rule(2) || s_.spark; });
        Add(Checkbox("Stop if true", &s_.stop), [this] { return !s_.spark && !Rule(7); });
    }

    void Open(VisualSpec spec, std::vector<VisualSpec> list, std::function<void(VisualChange)> apply) {
        apply_ = std::move(apply);
        labels_ = {"+ New rule"};
        entries_ = {spec};
        if (!spec.spark) for (auto& item : list) {
            const int kind = Choice(item.type);
            labels_.push_back(std::to_string(item.priority) + "  " +
                (kind == 7 ? "Imported" : kinds[kind]) + "   " + item.range + (item.multiple ? " …" : "") +
                (item.stop ? "   Stop" : ""));
            entries_.push_back(std::move(item));
        }
        selected_ = 0;
        Select();
    }

    bool Commit(VisualAction action) {
        try {
            if (action != VisualAction::Apply && !s_.index) throw std::invalid_argument("Select an existing rule.");
            apply_({Draft(), action, {}});
            return true;
        } catch (const std::exception& e) {
            error_ = e.what();
            return false;
        }
    }
    void Close() { apply_ = {}; }
    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override {
        if (!s_.spark) return "Conditional Formatting Rules Manager";
        return s_.index ? "Sparkline Properties" : "Insert Sparkline";
    }
    ModalSizePreference GetModalSizePreference() const override { return {76, s_.spark ? 15 : 20}; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    Element Render() override {
        Elements rows;
        for (const auto& row : rows_) if (row.show()) rows.push_back(row.control->Render());
        rows.push_back(Preview());
        if (!error_.empty()) rows.push_back(paragraph(error_) | color(Color::RedLight));
        return vbox(std::move(rows)) | frame;
    }

private:
    bool Rule(int i) const { return !s_.spark && choice_ == i; }
    void Select() {
        s_ = entries_.at(selected_);
        choice_ = Choice(s_.type);
        error_.clear();
    }
    VisualSpec Draft() const {
        auto draft = s_;
        if (!draft.spark && !draft.index) draft.type = choice_ == 6 ? 16 : choice_;
        for (auto* rgb : {&draft.rgb, &draft.accent})
            if (!rgb->empty() && rgb->front() == '#') rgb->erase(0, 1);
        return draft;
    }
    void Add(Component control, std::function<bool()> show) {
        controls_->Add(Maybe(control, show));
        rows_.push_back({control, show});
    }
    Component Editor(std::string& value, std::string hint) {
        InputOption option;
        option.multiline = false;
        option.transform = [this](InputState state) { return theme_.InputTransform(std::move(state)); };
        return ClipboardController::MakeInput(&value, std::move(hint), option);
    }
    void ColorField(std::string label, std::string& value, std::function<bool()> show) {
        auto field = Editor(value, "RRGGBB");
        Add(Renderer(field, [field, label, &value] {
            Color swatch;
            const auto hex = value.size() == 6 ? "#" + value : value;
            const bool valid = hex.size() == 7 && hex.front() == '#' && ParseThemeColor(hex, swatch);
            return hbox({text(label) | size(WIDTH, EQUAL, 18), field->Render() | size(WIDTH, EQUAL, 12),
                valid ? text("   ") | bgcolor(swatch) : text("Invalid RGB") | color(Color::RedLight)});
        }), show);
    }
    void Field(std::string label, std::string& value, std::string hint, std::function<bool()> show) {
        auto field = Editor(value, std::move(hint));
        Add(Renderer(field, [field, label] {
            return hbox({text(label) | size(WIDTH, EQUAL, 18), field->Render() | flex});
        }), show);
    }

    Element Preview() {
        if (Rule(7)) return text("Imported rule • move or delete only") | dim;
        auto spec = Draft();
        spec.index.reset();
        spec.multiple = false;
        spec.range = "A1:A6";
        spec.destination = "B1";
        const std::string key = std::to_string(spec.spark) + "/" + std::to_string(spec.type) + "/" +
            std::to_string(spec.op) + "/" + spec.first + "/" + spec.second + "/" + spec.rgb + "/" +
            spec.minimum + "/" + spec.maximum + "/" + std::to_string(spec.icons) + "/" +
            spec.accent + "/" + spec.rank + std::to_string(spec.markers) + std::to_string(spec.axis) +
            std::to_string(spec.reverse) + std::to_string(spec.bottom);
        const std::vector<std::string> sample{"-5","4","12","4","8","20"};
        if (key != key_) {
            incomplete_ = false;
            preview_.clear();
            key_ = key;
            try {
                SpreadsheetSession session;
                for (size_t i = 0; i < sample.size(); ++i) session.At(0).SetCell({i,0}, sample[i]);
                session.Synchronize();
                VisualChange change{spec, VisualAction::Apply, {}};
                ReplayVisual(session, 0, change);
                preview_ = EvaluateVisuals(session, 0, {{0,0},{5,1}});
            } catch (const std::exception&) {
                incomplete_ = true;
            }
        }
        if (incomplete_) return text("Complete the fields for a sample preview.") | dim;
        Elements cells{text("Sample A1:A6   ") | dim};
        if (spec.spark) {
            const auto it = preview_.find({0,1});
            if (it != preview_.end() && it->second.plot) cells.push_back(DrawSpark(*it->second.plot, 22));
        } else for (size_t i = 0; i < sample.size(); ++i) {
            const auto& v = preview_[{i,0}];
            auto item = text(" " + v.icon + sample[i] + " ");
            if (v.fill) item |= bgcolor(VisualColor(*v.fill));
            if (v.bar) item = vbox({item, gauge(static_cast<float>(std::abs(v.bar))) | color(VisualColor(v.bar_color))});
            cells.push_back(item | size(WIDTH, EQUAL, 7));
        }
        return hbox(std::move(cells));
    }
    struct Row { Component control; std::function<bool()> show; };
    std::vector<Row> rows_;
    const Theme& theme_;
    Component controls_ = Container::Vertical({});
    VisualSpec s_;
    std::vector<VisualSpec> entries_;
    std::vector<std::string> labels_;
    int selected_ = 0, choice_ = 0;
    std::function<void(VisualChange)> apply_;
    bool incomplete_ = false;
    VisualMap preview_;
    std::string key_, error_;
};

VisualModal::VisualModal(const Theme& theme, std::function<void()> close)
    : content_(std::make_shared<VisualContent>(theme)), window_(Make<ModalWindow>(content_, &theme, close)),
      close_(std::move(close)) {
    window_->SetMaximizeEnabled(false);
    window_->SetCycleBodyWithFooter(true);
    window_->SetWrapFooterButtons(true);
}
Component VisualModal::View() const { return window_; }
void VisualModal::Open(VisualSpec spec, std::vector<VisualSpec> list, std::function<void(VisualChange)> apply) {
    content_->Open(spec, std::move(list), std::move(apply));
    const auto run = [this](VisualAction action) { if (content_->Commit(action)) close_(); };
    std::vector<ModalWindow::FooterButton> buttons;
    if (!spec.spark) {
        buttons.push_back({"Up", [run] { run(VisualAction::Raise); }});
        buttons.push_back({"Down", [run] { run(VisualAction::Lower); }});
    }
    if (!spec.spark || spec.index) buttons.push_back({"Delete", [run] { run(VisualAction::Remove); }});
    auto left = buttons.size();
    buttons.push_back({"Cancel", close_});
    buttons.push_back({"Apply", [run] { run(VisualAction::Apply); }, ButtonRole::Primary});
    window_->SetFooterButtons(std::move(buttons), left);
    open_ = true;
    window_->TakeFocus();
}
void VisualModal::Close() {
    open_ = false;
    content_->Close();
}
} // namespace textlt
