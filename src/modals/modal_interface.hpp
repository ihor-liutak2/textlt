#pragma once

#include <string>
#include <ftxui/component/component.hpp>
#include <ftxui/dom/elements.hpp>

namespace textlt {

struct ModalSizePreference {
    int width = 0;
    int height = 0;
};

enum class ModalFrameStyle {
    HeaderInsideBorder,
    TitleInBorder,
};

class IModalContent {
public:
    virtual ~IModalContent() = default;

    // Returns the ftxui::Element to be rendered as the content of the modal.
    virtual ftxui::Element Render() = 0;

    // Returns the main ftxui::Component that handles events for the content.
    // This component will receive focus and events when the modal is active.
    virtual ftxui::Component GetMainComponent() = 0;

    // Route input only to the content while it owns a blocking overlay.
    virtual bool HasExclusiveInput() const { return false; }

    // Returns the title of the modal window.
    virtual std::string GetTitle() = 0;

    // Allows modal content to customize the title area for window-style frames.
    virtual ftxui::Element RenderTitle() {
        return ftxui::text(GetTitle());
    }

    // Allows modal content to request a preferred outer modal size.
    virtual ModalSizePreference GetModalSizePreference() const { return {}; }

    // Allows modal content to choose the outer modal frame.
    virtual ModalFrameStyle GetModalFrameStyle() const {
        return ModalFrameStyle::HeaderInsideBorder;
    }

    // Allows modal content to provide live footer status text.
    virtual std::string GetFooterText() const { return {}; }

    // Complex modals may provide a multi-row footer. Existing modals continue
    // to use ModalWindow's standard single-row footer by default.
    virtual bool HasCustomFooter() const { return false; }
    virtual int GetCustomFooterHeight() const { return 1; }
    virtual ftxui::Element RenderCustomFooter() { return ftxui::text(""); }

    // Standard footers may place status text above the action buttons while
    // retaining ModalWindow's shared button handling and keyboard navigation.
    virtual bool FooterTextAboveButtons() const { return false; }
    virtual bool FooterStatusSeparatorAsGap() const { return false; }
};

} // namespace textlt
