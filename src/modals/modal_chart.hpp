#pragma once

#include "sheet/chart_editor.hpp"
#include <ftxui/component/component.hpp>
#include <functional>
#include <memory>

namespace textlt {
struct Theme;
class ChartContent;
class ModalWindow;

class ChartModal {
public:
    using Commit = std::function<void(ChartEditor&, bool)>;
    ChartModal(const Theme&, std::function<void()> close);
    ftxui::Component View() const;
    void Open(const fm_workbook&, ChartEditor, Commit);
    void Close();
    bool IsOpen() const { return open_; }

private:
    bool open_ = false;
    std::shared_ptr<ChartContent> content_;
    std::shared_ptr<ModalWindow> window_;
};
} // namespace textlt
