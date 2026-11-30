#include "notification_manager.hpp"
#include "notification_overlay.hpp"
#include "theme.hpp"

#include "ftxui/component/component.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/dom/node.hpp"
#include "ftxui/screen/screen.hpp"

#include <iostream>
#include <string>
#include <utility>

int main() {
    using namespace ftxui;

    App app = App::FixedSize(64, 20);
    textlt::NotificationManager manager;
    textlt::NotificationOverlay overlay(manager, app);
    manager.SetOnChanged([&] { overlay.StateChanged(); });

    manager.Success("Expires without user input.");
    Screen frame(64, 20);
    Render(frame, overlay.Render(textlt::FallbackTheme()));
    const std::string frame_text = frame.ToString();
    if (frame_text.find("Expires without user input.") == std::string::npos) {
        std::cerr << frame_text << '\n';
        return 1;
    }
    manager.DismissNewest();

    // Wide screens show a short, right-aligned rectangle even for short messages.
    {
        App wide_app = App::FixedSize(100, 20);
        textlt::NotificationManager wide_manager;
        textlt::NotificationOverlay wide_overlay(wide_manager, wide_app);
        wide_manager.Success("Copied.");
        wide_manager.Warning("Check this.");
        Screen wide_frame(100, 20);
        Render(wide_frame, wide_overlay.Render(textlt::FallbackTheme()));
        if (wide_frame.PixelAt(28, 10).character != "✓" ||
            wide_frame.PixelAt(28, 15).character != "!" ||
            wide_frame.PixelAt(95, 15).character != "×") return 3;
        Mouse click;
        click.button = Mouse::Left;
        click.motion = Mouse::Pressed;
        click.x = 95;
        click.y = 15;
        if (!wide_overlay.HandleEvent(Event::Mouse("", click)) ||
            wide_manager.Visible().size() != 1 ||
            wide_manager.Visible().back().message != "Copied.") return 4;

        Screen raised_frame(100, 20);
        Render(raised_frame, wide_overlay.Render(textlt::FallbackTheme(), 6));
        if (raised_frame.PixelAt(95, 11).character != "×" ||
            wide_overlay.HandleEvent(Event::Mouse("", click))) return 6;
        click.y = 11;
        if (!wide_overlay.HandleEvent(Event::Mouse("", click)) || !wide_manager.Empty()) return 7;
    }

    // Narrow terminals wrap the message without losing the dismiss button.
    {
        App narrow_app = App::FixedSize(20, 12);
        textlt::NotificationManager narrow_manager;
        textlt::NotificationOverlay narrow_overlay(narrow_manager, narrow_app);
        narrow_manager.Error("This message must wrap cleanly.");
        Screen narrow_frame(20, 12);
        Render(narrow_frame, narrow_overlay.Render(textlt::FallbackTheme()));
        const auto narrow_text = narrow_frame.ToString();
        if (narrow_text.find("This message") == std::string::npos ||
            narrow_text.find("must wrap") == std::string::npos ||
            narrow_text.find("cleanly.") == std::string::npos ||
            narrow_text.find("×") == std::string::npos ||
            narrow_text.find("This message must wrap") != std::string::npos) {
            std::cerr << narrow_text << '\n';
            return 5;
        }
    }

    auto renderer = Renderer([&] {
        auto element = overlay.Render(textlt::FallbackTheme());
        if (manager.Empty()) app.Exit();
        return element;
    });
    auto root = CatchEvent(renderer, [&](Event event) {
        return overlay.HandleEvent(std::move(event));
    });

    manager.Success("Expires without user input.");
    app.Loop(root);
    if (!manager.Empty()) return 2;
    overlay.Stop();
}
