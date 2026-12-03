#pragma once

#include <array>
#include <functional>
#include <optional>

#include "editor/text_processor_target.hpp"
#include "ftxui/component/component.hpp"
#include "json_tools.hpp"
#include "theme.hpp"

namespace textlt {

class JsonToolsModal {
public:
    using Read = std::function<bool(ProcessorTarget, std::string&, std::string&)>;
    using Replace = std::function<bool(ProcessorTarget, const std::string&, std::string&)>;
    using Copy = std::function<bool(const std::string&)>;
    using OpenTab = std::function<void(const std::string&)>;

    void Configure(const Theme& theme, Read read, Replace replace, Copy copy, OpenTab open_tab,
                   std::function<void()> close);
    bool Open();
    void Close();
    bool IsOpen() const { return open_; }
    ftxui::Component View() const { return view_; }

private:
    enum Tab { Document, QueryBuilder, Search, Transform, Compare, Statistics };
    struct Preview {
        std::vector<std::string> lines;
        int top = 0;
        int left = 0;
        int height = 1;
        int width = 1;
        int marked = -1;
        ftxui::Box box{};
        ftxui::Component component;
    };
    struct Field {
        std::string label;
        std::string value;
        std::string hint;
    };

    JsonToolsSession& Session() { return sessions_[source_]; }
    const JsonToolsSession& Session() const { return sessions_[source_]; }
    ProcessorTarget Target() const;
    void SwitchSource();
    void SelectTab(int tab);
    void RunSelected();
    void RunProcessor(const std::string& operation);
    void RunQueryAction(const std::string& action);
    void RunSearchAction(const std::string& action);
    void RefreshLists();
    void RefreshPreviews(bool refresh_original = false);
    void SetPreview(Preview& preview, const std::string& text);
    bool PreviewEvent(Preview& preview, ftxui::Event event);
    ftxui::Element RenderPreview(Preview& preview, int width, int height, const std::string& title);
    ftxui::Element Render();
    ftxui::Element RenderPopup();
    void Prompt(std::string title, std::vector<Field> fields, std::function<void()> submit);
    void SubmitPopup();
    void DismissPopup();
    void Apply();
    void Reset();
    void CopyText(const std::string& text);
    std::string SelectedPath() const;
    const std::string& DisplayedResult() const;
    std::string FieldValue(std::size_t index) const { return fields_.at(index).value; }

    const Theme* theme_ = nullptr;
    Read read_;
    Replace replace_;
    Copy copy_;
    OpenTab open_tab_;
    std::function<void()> close_;
    bool open_ = false;
    bool has_selection_ = false;
    int tab_ = Document;
    int source_ = 0;
    int layer_ = 0;
    int command_index_ = 0;
    int path_index_ = 0;
    int condition_index_ = 0;
    bool showing_conditions_ = false;
    bool showing_matches_ = false;
    std::optional<std::string> navigation_preview_;
    std::string status_;
    std::string error_;
    std::string document_label_ = "Entire Document";
    std::string selection_label_ = "Selected Text";
    std::array<JsonToolsSession, 2> sessions_;
    std::array<JsonQuery, 2> queries_;
    std::vector<std::string> command_labels_;
    std::vector<std::string> path_labels_;
    std::vector<std::string> path_values_;
    std::vector<std::string> condition_labels_;
    std::vector<Field> fields_;
    std::string popup_title_;
    std::function<void()> submit_;
    Preview original_;
    Preview result_;
    ftxui::Component view_;
    ftxui::Component document_button_;
    ftxui::Component selection_button_;
    std::vector<ftxui::Component> tabs_;
    ftxui::Component commands_;
    ftxui::Component paths_;
    ftxui::Component conditions_;
    ftxui::Component run_;
    std::vector<ftxui::Component> actions_;
    ftxui::Component popup_;
    ftxui::Component popup_apply_;
    ftxui::Component popup_close_;
    std::array<ftxui::Component, 4> inputs_;
    std::array<std::string, 4> input_values_;
    std::array<int, 4> input_cursors_{};
};

} // namespace textlt
