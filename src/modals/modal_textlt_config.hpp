#pragma once

#include <functional>
#include <memory>
#include <optional>

#include "ftxui/component/component.hpp"

namespace textlt {

namespace connect_ui { class ConnectWorkspace; }
class ModalWindow;
class TextLTConfigContent;
struct Theme;

class TextLTConfigModal {
public:
    using ReadClipboard = std::function<void(std::function<void(std::optional<std::string>)>)>;
    void Configure(const Theme& theme, connect_ui::ConnectWorkspace& workspace,
                   std::function<bool(const std::string&)> copy, ReadClipboard read, std::function<void()> close);
    void Open();
    void Close();
    void Tick();
    bool IsOpen() const { return open_; }
    ftxui::Component View() const;

private:
    bool open_ = false;
    std::shared_ptr<TextLTConfigContent> content_;
    std::shared_ptr<ModalWindow> modal_;
};

} // namespace textlt
