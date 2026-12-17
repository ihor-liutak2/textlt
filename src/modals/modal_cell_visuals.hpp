#pragma once
#include "sheet/cell_visuals.hpp"
#include <ftxui/component/component.hpp>

namespace textlt {
class ModalWindow;
class VisualContent;
struct Theme;
class VisualModal {
public:
    VisualModal(const Theme&, std::function<void()> close);
    void Open(VisualSpec, std::vector<VisualSpec>, std::function<void(VisualChange)>);
    bool IsOpen() const { return open_; }
    ftxui::Component View() const;
    void Close();
private:
    bool open_ = false;
    std::shared_ptr<VisualContent> content_;
    std::shared_ptr<ModalWindow> window_;
    std::function<void()> close_;
};
}
