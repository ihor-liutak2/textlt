#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ftxui/component/component.hpp"

namespace textlt {

class ModalWindow;
class SheetFunctionContent;
struct Theme;

class SheetFunctionModal {
public:
    using Insert = std::function<bool(const std::string&, std::string)>;

    SheetFunctionModal(const Theme& theme, std::function<void()> close, std::function<void()> pick);
    ftxui::Component View() const;
    void Open(std::string address, const std::vector<std::string>& recent, Insert insert);
    void Close();
    void FinishRangePick(std::optional<std::string> range);
    bool IsOpen() const { return open_; }
    bool IsPickingRange() const;

private:
    bool open_ = false;
    std::shared_ptr<SheetFunctionContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
