#include "modal_text_statistics.hpp"

#include <optional>
#include <utility>

#include "unicode_case.hpp"
#include "unicode_word.hpp"

namespace textlt {
namespace {

struct TextCounts {
    size_t words = 0;
    size_t characters = 0;
    size_t non_whitespace_characters = 0;
    size_t lines = 1;
    size_t non_blank_lines = 0;
    size_t paragraphs = 0;
};

bool IsWhitespace(std::uint32_t codepoint) {
    return codepoint == ' ' || (codepoint >= '\t' && codepoint <= '\r') ||
        codepoint == 0x85 || codepoint == 0xA0 || codepoint == 0x1680 ||
        (codepoint >= 0x2000 && codepoint <= 0x200A) ||
        codepoint == 0x2028 || codepoint == 0x2029 || codepoint == 0x202F ||
        codepoint == 0x205F || codepoint == 0x3000;
}

TextCounts CountText(std::string_view text) {
    TextCounts counts;
    bool inside_word = false;
    bool inside_paragraph = false;
    bool line_has_text = false;
    const auto finish_line = [&] {
        counts.non_blank_lines += line_has_text;
        counts.paragraphs += line_has_text && !inside_paragraph;
        inside_paragraph = line_has_text;
        line_has_text = false;
    };

    // Both the document and the selection use the editor's LF line separators.
    for (size_t offset = 0, length = 0; offset < text.size(); offset += length) {
        std::uint32_t codepoint = 0;
        const bool valid = unicode::DecodeUtf8At(text, offset, codepoint, length);
        const bool word_character = valid && unicode::IsWordCodepoint(codepoint);
        const bool whitespace = valid && IsWhitespace(codepoint);
        ++counts.characters;
        counts.non_whitespace_characters += !whitespace;
        counts.words += word_character && !inside_word;
        inside_word = word_character;
        line_has_text |= !whitespace;
        if (codepoint == '\n') {
            ++counts.lines;
            finish_line();
        }
    }
    finish_line();
    return counts;
}

} // namespace

class TextStatisticsContent : public IModalContent {
public:
    TextStatisticsContent(const Theme* theme, std::function<void()> on_close)
        : theme_(theme),
          body_(ftxui::CatchEvent(ftxui::Renderer([this] { return Render(); }),
              [on_close = std::move(on_close)](ftxui::Event event) {
                  if (event != ftxui::Event::Return) return false;
                  on_close();
                  return true;
              })) {}

    void SetText(std::string_view document, std::string_view selection) {
        document_ = CountText(document);
        selection_.reset();
        if (!selection.empty()) {
            selection_ = CountText(selection);
        }
    }

    ftxui::Element Render() override {
        using namespace ftxui;
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        const auto value_cell = [](std::string value) {
            return text(std::move(value)) | align_right | size(WIDTH, EQUAL, 11);
        };
        const auto row = [&](const char* label, size_t TextCounts::* field) {
            Elements cells{
                text(label) | color(theme.modal_text_color),
                filler(),
                value_cell(std::to_string(document_.*field)),
            };
            if (selection_) {
                cells.push_back(value_cell(std::to_string((*selection_).*field)));
            }
            return hbox(std::move(cells));
        };

        Elements headings{filler(), value_cell("Document")};
        if (selection_) {
            headings.push_back(value_cell("Selection"));
        }

        return hbox({
            text("  "),
            vbox({
                hbox(std::move(headings)) | bold | color(theme.modal_accent),
                separator() | color(theme.modal_border),
                row("Words", &TextCounts::words),
                row("Characters", &TextCounts::characters),
                row("Characters (no whitespace)", &TextCounts::non_whitespace_characters),
                row("Lines", &TextCounts::lines),
                row("Non-blank lines", &TextCounts::non_blank_lines),
                row("Paragraphs", &TextCounts::paragraphs),
            }) | xflex,
            text("  "),
        });
    }

    ftxui::Component GetMainComponent() override { return body_; }
    std::string GetTitle() override { return "Text Statistics"; }
    ModalSizePreference GetModalSizePreference() const override { return {58, 12}; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }

private:
    const Theme* theme_;
    ftxui::Component body_;
    TextCounts document_;
    std::optional<TextCounts> selection_;
};

TextStatisticsModal::TextStatisticsModal(const Theme* theme, std::function<void()> on_close)
    : content_(std::make_shared<TextStatisticsContent>(theme, on_close)),
      window_(std::make_shared<ModalWindow>(content_, theme, on_close)) {
    window_->SetHeaderCloseVisible(false);
    window_->SetBodyFrameScrolling(false);
    window_->SetFooterButtons({{"Close", std::move(on_close), ButtonRole::Cancel}});
}

void TextStatisticsModal::SetText(std::string_view document, std::string_view selection) {
    content_->SetText(document, selection);
}

} // namespace textlt
