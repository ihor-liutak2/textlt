#include "modals/modal_chart.hpp"

#include "graphics/renderer.hpp"
#include "modals/modal_window.hpp"
#include <ftxui/screen/terminal.hpp>
#include <algorithm>
#include <utility>

namespace textlt {
using namespace ftxui;

class ChartContent : public IModalContent {
public:
    explicit ChartContent(const Theme& theme) : theme_(theme) {
        tabs_ = Toggle(std::vector<std::string>{"Data", "Series", "Style", "Size"}, &page_);
        Choice(0,"Type",fields_.type,{"Column","Bar","Line","Area","Pie","Scatter","Doughnut"});
        Field(0,"Title",fields_.title,"Chart title");
        Field(0,"Range",fields_.range,"A1:C10");
        Choice(0,"Series in",fields_.direction,{"Auto","Columns","Rows"});
        Choice(0,"Header row",fields_.header_row,{"Auto","Yes","No"});
        Choice(0,"Header col",fields_.header_column,{"Auto","Yes","No"});

        Action(1,"Series",[this] {
            if (draft_->series.empty()) return std::string("No series");
            return std::to_string(index_+1)+" of "+std::to_string(draft_->series.size());
        },[this](int step) {
            auto count = draft_->series.size();
            if (count) index_ = (index_+(step > 0 ? 1 : count-1))%count;
            LoadSeries();
        });
        Field(1,"Name",series_.name,"Label or =A1");
        Field(1,"Labels / X",series_.categories,"A2:A10");
        Field(1,"Values / Y",series_.values,"B2:B10");
        Field(1,"Color",series_.color,"RRGGBB");
        Action(1,"",[this] {
            return index_ < draft_->series.size() && draft_->series[index_].removed ?
                "Restore series" : "Remove series";
        },[this](int) {
            if (index_ >= draft_->series.size()) return;
            auto& edit = draft_->series[index_];
            edit.removed = !edit.removed;
            Refresh();
        });
        Action(1,"",[] { return "Add series"; },[this](int) {
            index_ = draft_->series.size();
            draft_->series.push_back({{}, {}, false, true});
            LoadSeries();
            Refresh();
            pages_[1][1].control->TakeFocus();
        });

        Choice(2,"Legend",fields_.legend,{"None","Bottom","Top","Left","Right","Top right"});
        Action(2,"Overlay",[this] { return fields_.overlay ? "Yes" : "No"; },[this](int) {
            fields_.overlay = !fields_.overlay;
            Refresh();
        });
        Field(2,"X title",fields_.horizontal,"Horizontal axis");
        Field(2,"Y title",fields_.vertical,"Vertical axis");
        Field(2,"Background",fields_.background,"RRGGBB");
        Field(2,"Hole %",fields_.hole,"Doughnut only");
        Field(3,"Position",fields_.anchor,"D2");
        Field(3,"Width px",fields_.width,"480");
        Field(3,"Height px",fields_.height,"288");

        Components panels;
        for (auto& page : pages_) {
            Components controls;
            for (auto& row : page) controls.push_back(row.control);
            panels.push_back(Container::Vertical(std::move(controls)));
        }
        auto pages = Container::Tab(std::move(panels), &page_);
        auto zoom = Container::Horizontal({Zoom("−",-1),Zoom("Fit",0),Zoom("+",1)});
        zoom_ = zoom;
        controls_ = CatchEvent(Container::Vertical({tabs_,pages,zoom}), [this](Event e) {
            if (!e.is_mouse() || !preview_box_.Contain(e.mouse().x,e.mouse().y)) return false;
            if (e.mouse().button == Mouse::WheelUp) ChangeZoom(1);
            else if (e.mouse().button == Mouse::WheelDown) ChangeZoom(-1);
            else return false;
            return true;
        });
    }

    void Open(const fm_workbook& book, ChartEditor draft, ChartModal::Commit commit) {
        book_ = &book;
        draft_ = std::move(draft);
        commit_ = std::move(commit);
        page_ = 0;
        index_ = 0;
        scale_ = 100;
        fields_ = draft_->settings;
        Refresh();
        LoadSeries();
    }

    void FocusType() { pages_[0][0].control->TakeFocus(); }

    void Close() {
        commit_ = {};
        book_ = nullptr;
        draft_.reset();
        scene_ = {};
    }

    bool Commit(bool remove) {
        try {
            if (!draft_) return false;
            if (remove ? !Editing() : !Ready()) return false;
            commit_(*draft_,remove);
            return true;
        } catch (const std::exception& e) {
            error_ = e.what();
            return false;
        }
    }

    Component GetMainComponent() override { return controls_; }
    bool Editing() const { return draft_ && draft_->Editing(); }
    bool Ready() const { return !scene_.Layers().empty(); }
    std::string GetTitle() override { return Editing() ? "Chart Properties" : "Insert Chart"; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    ModalSizePreference GetModalSizePreference() const override {
        const auto screen = Terminal::Size();
        return {std::clamp(screen.dimx-4,24,148),std::clamp(screen.dimy-2,9,46)};
    }

    Element Render() override {
        if (!draft_) return emptyElement();
        const auto dimensions = GetModalSizePreference();
        const int width = dimensions.width-2;
        const int height = dimensions.height-3;
        const bool compact = width < 64;
        const int settings = compact ? width : std::clamp(width/3,31,43);
        const int preview_width = compact ? width : width-settings-2;
        const int preview_height = std::max(1,(compact ? height/2 : height)-2);
        Elements fields;
        for (const auto& row : pages_[page_]) {
            const bool active = row.control->Focused();
            fields.push_back(hbox({text(active ? "› " : "  ") | color(theme_.modal_accent),
                text(row.caption) | size(WIDTH,EQUAL,11) | (active ? bold : dim),
                row.control->Render() | xflex}) | size(HEIGHT,EQUAL,1));
        }
        auto form = vbox({tabs_->Render(),text(""),vbox(std::move(fields)) | yframe | flex}) |
            size(WIDTH,EQUAL,settings);
        Element drawing = filler();
        if (!scene_.Layers().empty()) {
            auto box = scene_.Layers().front().box;
            auto view = graphics::Viewport::Fit(preview_width,preview_height,box);
            const double factor = scale_/100.;
            view.dots.x.x *= factor;
            view.dots.y.y *= factor;
            view.dots.origin = {preview_width-view.dots.x.x*box.width/2,
                preview_height*2-view.dots.y.y*box.height/2};
            drawing = graphics::Overlay(graphics::Render(scene_,view));
        }
        auto preview = vbox({hbox({text(" Preview") | bold | color(theme_.modal_accent),filler(),
            text(std::to_string(scale_)+"% "),zoom_->Render()}),
            drawing | size(HEIGHT,EQUAL,preview_height) | reflect(preview_box_)}) |
            size(WIDTH,EQUAL,preview_width);
        auto body = compact ? vbox({form | flex,preview}) : hbox({form,text("  "),preview});
        const std::string hint = page_ == 1 ? "Name or =A1   Labels and values use ranges   Color uses RRGGBB" :
            page_ == 2 ? "Axis titles apply to Cartesian charts. Hole size applies to doughnuts." :
            page_ == 3 ? "Position is the top-left cell. Size uses 96 dpi pixels." :
            "Click choices or use ← →   Tab to navigate   Scroll preview to zoom";
        return vbox({body | flex,error_.empty() ? text(hint) | dim : text(error_) | color(Color::RedLight)});
    }

private:
    struct Row { std::string caption; Component control; };
    void LoadSeries() {
        if (index_ >= draft_->series.size()) index_ = 0;
        series_ = draft_->series.empty() ? ChartSeriesFields{} : draft_->series[index_].fields;
    }
    void Refresh() {
        scene_ = {};
        error_.clear();
        draft_->settings = fields_;
        try { scene_.Add(draft_->Preview(*book_)); }
        catch (const std::exception& e) { error_ = e.what(); }
        LoadSeries();
    }
    void Field(int page, std::string caption, std::string& value, std::string placeholder) {
        InputOption options;
        options.multiline = false;
        options.on_change = [this,page] {
            if (page == 1 && index_ < draft_->series.size()) draft_->series[index_].fields = series_;
            Refresh();
        };
        pages_[page].push_back({std::move(caption),Input(&value,std::move(placeholder),std::move(options))});
    }
    void Action(int page, std::string caption, std::function<std::string()> label, std::function<void(int)> run) {
        auto options = ButtonOption::Simple();
        options.transform = [this,label](const EntryState& state) {
            auto spec = ButtonSpecFromLabel(label(),ButtonRole::Utility,ButtonVariant::Minimal);
            return RenderModalFlatButton(theme_,spec,state.focused || state.active,0);
        };
        auto control = Button("",[run] { run(1); },options);
        pages_[page].push_back({std::move(caption),CatchEvent(control,[run](Event e) {
            if (e != Event::ArrowLeft && e != Event::ArrowRight) return false;
            run(e == Event::ArrowRight ? 1 : -1);
            return true;
        })});
    }
    void Choice(int page, std::string caption, int& value, std::vector<std::string> labels) {
        int count = static_cast<int>(labels.size());
        Action(page,std::move(caption),[labels = std::move(labels),&value] { return labels.at(value)+" ›"; },
            [this,&value,count](int step) { value = (value+step+count)%count; Refresh(); });
    }
    void ChangeZoom(int step) { scale_ = step ? std::clamp(scale_+step*25,25,300) : 100; }
    Component Zoom(std::string label, int step) {
        auto options = ButtonOption::Simple();
        options.transform = [this](const EntryState& state) {
            return RenderModalFlatButton(theme_,ButtonSpecFromLabel(state.label,ButtonRole::Utility),state.focused,1);
        };
        return Button(std::move(label),[this,step] { ChangeZoom(step); },options);
    }

    const Theme& theme_;
    const fm_workbook* book_ = nullptr;
    std::optional<ChartEditor> draft_;
    ChartModal::Commit commit_;
    ChartSettings fields_;
    ChartSeriesFields series_;
    graphics::Document scene_;
    std::array<std::vector<Row>,4> pages_;
    int page_ = 0, scale_ = 100;
    size_t index_ = 0;
    std::string error_;
    Component controls_, tabs_, zoom_;
    Box preview_box_;
};

ChartModal::ChartModal(const Theme& theme, std::function<void()> close)
    : content_(std::make_shared<ChartContent>(theme)), window_(Make<ModalWindow>(content_,&theme,close)) {
    window_->SetCycleBodyWithFooter(true);
    window_->SetFooterSeparatorVisible(false);
    window_->SetWrapFooterButtons(true);
    window_->SetBodyFrameScrolling(false);
    window_->SetFooterButtons({
        {"Delete", [this,close] { if (content_->Commit(true)) close(); }, ButtonRole::Danger,
            [this] { return content_->Editing(); }},
        {"Cancel",close,ButtonRole::Cancel,{}},
        {"Apply",[this,close] { if (content_->Commit(false)) close(); },ButtonRole::Primary,
            [this] { return content_->Ready(); }}
    },1);
}
Component ChartModal::View() const { return window_; }
void ChartModal::Open(const fm_workbook& book, ChartEditor editor, Commit commit) {
    content_->Open(book,std::move(editor),std::move(commit));
    open_ = true;
    content_->FocusType();
}
void ChartModal::Close() {
    open_ = false;
    content_->Close();
}
} // namespace textlt
