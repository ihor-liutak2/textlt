#include "modals/modal_text_processors.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "app_resources.hpp"
#include "editor/clipboard_controller.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/screen.hpp"
#include "json_utils.hpp"

namespace {

void Require(bool condition, const char* message) {
    std::cerr << "Check: " << message << '\n';
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void Click(textlt::TextProcessorsModal& modal, const std::string& label, bool from_top = false) {
    ftxui::Screen frame(104, 34);
    ftxui::Render(frame, modal.View()->Render());
    for (int row = 0; row < frame.dimy(); ++row) {
        const int y = from_top ? row : frame.dimy() - 1 - row;
        for (int x = 0; x + static_cast<int>(label.size()) <= frame.dimx(); ++x) {
            size_t i = 0;
            while (i < label.size() && frame.PixelAt(x + static_cast<int>(i), y).character == label.substr(i, 1)) ++i;
            if (i != label.size()) continue;
            ftxui::Mouse mouse;
            mouse.x = x;
            mouse.y = y;
            mouse.button = ftxui::Mouse::Left;
            modal.View()->OnEvent(ftxui::Event::Mouse("", mouse));
            return;
        }
    }
    throw std::runtime_error("Button missing: " + label);
}

std::string RenderPanel(textlt::TextProcessorsModal& modal) {
    ftxui::Screen frame(104, 34);
    ftxui::Render(frame, modal.View()->Render());
    std::string rendered;
    for (int y = 0; y < frame.dimy(); ++y) {
        for (int x = 0; x < frame.dimx(); ++x) rendered += frame.PixelAt(x, y).character;
        rendered += '\n';
    }
    return rendered;
}

void TestQuickJsonTab() {
    using namespace ftxui;
    using textlt::QuickFileKind;
    using textlt::ProcessorTarget;
    std::string document = R"({"z":[1,2],"a":true})";
    std::string copied;
    auto target = ProcessorTarget::Document;
    int reads = 0;
    int writes = 0;
    textlt::TextProcessorsModal modal(nullptr,
        [&](ProcessorTarget actual, std::string& text, std::string&) {
            Require(actual == target, "JSON Quick command uses the correct target");
            text = document;
            ++reads;
            return true;
        },
        [&](ProcessorTarget actual, const std::string& text, std::string&) {
            Require(actual == target, "JSON Quick writes to the same target");
            document = text;
            ++writes;
            return true;
        },
        [&](const std::string& text) {
            copied = text;
            return true;
        });
    const auto event = [&](Event input) { modal.View()->OnEvent(input); };
    const auto show_json = [&] {
        modal.OpenQuick(true, QuickFileKind::Json);
        event(Event::Character('j'));
    };

    for (auto file : {QuickFileKind::Plain, QuickFileKind::Code, QuickFileKind::Markdown}) {
        modal.OpenQuick(true, file);
        event(Event::Character('j'));
        Require(RenderPanel(modal).find("J JSON") == std::string::npos, "JSON tab stays hidden for other file types");
    }

    show_json();
    const auto panel = RenderPanel(modal);
    Require(panel.find("C Code") != std::string::npos, "JSON files still have the Code tab");
    Require(panel.find("Target · Whole document") != std::string::npos, "JSON tab defaults to the whole document");
    for (const char* command : {"Format / Beautify", "Validate", "Minify", "Search Key", "Search Value",
                                "Access by JSON Pointer", "Filter Array", "Sort Keys", "Escape JSON String",
                                "Compare JSON"}) {
        Require(panel.find(command) != std::string::npos, command);
    }

    event(Event::Character('1'));
    Require(!modal.IsOpen() && writes == 1 && document.find("\n  \"z\"") != std::string::npos,
        "Format runs immediately and preserves key order");

    show_json();
    Click(modal, "Search Key");
    Require(RenderPanel(modal).find("Enter the exact object key") != std::string::npos && reads == 1,
        "Search Key prompts before processing");
    event(Event::Character('z'));
    event(Event::Return);
    event(Event::Return);
    Require(textlt::Json::parse(copied) == textlt::Json::array({"/z"}) && writes == 1,
        "Search Key returns a copyable report");
    event(Event::Escape);
    Require(modal.IsOpen(), "Esc returns from the report to Quick Text Formatting");

    event(Event::ArrowDown);
    event(Event::Return);
    event(Event::Character('t'));
    event(Event::Return);
    Require(RenderPanel(modal).find("Match value") != std::string::npos && writes == 1,
        "A failed Search Value stays in the popup for correction");
    event(Event::Backspace);
    event(textlt::ClipboardController::PasteEvent("true"));
    event(Event::Return);
    event(Event::Return);
    Require(textlt::Json::parse(copied) == textlt::Json::array({"/a"}),
        "The corrected Search Value produces a report");
    event(Event::Escape);
    event(Event::Character('0'));
    event(Event::Escape);
    Require(modal.IsOpen() && writes == 1, "Esc cancels comparison without leaving the Quick Panel");

    target = ProcessorTarget::Selection;
    modal.OpenQuick(false, QuickFileKind::Json);
    Click(modal, "J JSON", true);
    event(Event::Character('3'));
    Require(!modal.IsOpen() && writes == 2 && document == R"({"z":[1,2],"a":true})",
        "JSON tab can be clicked and Minify uses the selection");
}

void TestJsonPopup() {
    using namespace ftxui;
    std::string document = R"({"z":[1],"a":true})";
    std::string copied;
    auto target = textlt::ProcessorTarget::Selection;
    int writes = 0;
    textlt::TextProcessorsModal modal(nullptr,
        [&](textlt::ProcessorTarget actual, std::string& text, std::string&) {
            Require(actual == target, "JSON reads the selected target");
            text = document;
            return true;
        },
        [&](textlt::ProcessorTarget actual, const std::string& text, std::string&) {
            Require(actual == target, "JSON replaces the selected target");
            document = text;
            ++writes;
            return true;
        },
        [&](const std::string& text) {
            copied = text;
            return true;
        });

    const auto event = [&](Event input) { modal.View()->OnEvent(input); };
    const auto paste = [&](const std::string& input) {
        event(textlt::ClipboardController::PasteEvent(input));
    };

    modal.Open();
    Click(modal, "Code", true);
    Click(modal, "JSON", true);
    Click(modal, "Delete Element");
    event(Event::ArrowDown);
    event(Event::ArrowLeft);
    event(Event::Return);
    paste("/z/-");
    event(Event::Tab);
    event(Event::TabReverse);
    event(Event::Tab);
    paste("{\n  \"b\": 2,\n  \"a\": 1\n}");
    event(Event::Return);
    Require(!modal.IsOpen() && writes == 1, "Keyboard submits both JSON parameters");
    Require(textlt::Json::parse(document).dump() == R"({"z":[1,{"b":2,"a":1}],"a":true})",
        "JSON insert preserves key order and accepts multiline paste");

    target = textlt::ProcessorTarget::Document;
    modal.Open();
    Click(modal, "Whole document", true);
    Click(modal, "Access by JSON Pointer");
    Click(modal, "Apply");
    paste("/missing");
    event(Event::Return);
    Require(modal.IsOpen() && writes == 1, "A failed JSON pointer leaves the document intact");
    // The failed popup stays active and retains the input. Correct it in place.
    for (int i = 0; i < 8; ++i) event(Event::Backspace);
    paste("/z/1");
    event(Event::Return);
    event(Event::Return);
    Require(copied == "{\n  \"b\": 2,\n  \"a\": 1\n}" && writes == 1, "Copy returns the complete report");
    event(Event::Escape);
    Require(modal.IsOpen(), "Escape closes only the JSON report");

    Click(modal, "Delete Element");
    Click(modal, "Apply");
    event(Event::Escape);
    Require(modal.IsOpen() && writes == 1, "Escape cancels JSON input without editing");
    event(Event::Escape);
    Require(!modal.IsOpen(), "Escape returns to the editor from Text Processors");

    modal.Open();
    document = "{";
    Click(modal, "Validate");
    event(Event::Return);
    Require(modal.IsOpen() && writes == 1, "Invalid JSON validation never replaces the document");
    document = "true";
    event(Event::Return);
    event(Event::Return);
    Require(copied == "Valid JSON." && writes == 1, "Valid JSON validation reports the result");
    event(Event::Escape);
    Click(modal, "Minify");
    event(Event::Return);
    Require(modal.IsOpen() && writes == 1, "Unchanged JSON skips document replacement");
}

} // namespace

int main(int argc, char** argv) try {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() /
        ("textlt-quick-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto defaults = root / "defaults";
    fs::create_directories(defaults / "text_parsers");
#ifdef _WIN32
    Require(_wputenv_s(L"APPDATA", root.c_str()) == 0, "Set test APPDATA");
    Require(_wputenv_s(L"TEXTLT_DATA_DIR", defaults.c_str()) == 0, "Set test resource path");
#else
    Require(setenv("XDG_CONFIG_HOME", root.c_str(), 1) == 0, "Set test XDG_CONFIG_HOME");
    Require(setenv("TEXTLT_DATA_DIR", defaults.c_str(), 1) == 0, "Set test resource path");
#endif
    std::ofstream(defaults / "default_text_parsers.json") << R"({
        "parsers": [{"id":"append","name":"Append","scope":"text","script":"text_parsers/append.lua",
        "pinned":true,"repeat_default":2,"params":[{"id":"suffix","label":"Suffix","type":"string","default":"!"}]}]
    })";
    std::ofstream(defaults / "text_parsers" / "append.lua")
        << "function transform(text, params) return text .. params.suffix end";

    const auto resources = textlt::FindTextProcessorsDirectory();
    std::cerr << "Processor resources: " << resources << '\n';
    Require(resources == defaults, "Expected the test processor resources");

    if (argc == 2 && std::string(argv[1]) == "--quick-json") {
        TestQuickJsonTab();
        fs::remove_all(root);
        return 0;
    }

    if (argc == 2 && std::string(argv[1]) == "--json") {
        TestJsonPopup();
        fs::remove_all(root);
        return 0;
    }

    auto expected_target = textlt::ProcessorTarget::Selection;
    std::string result;
    textlt::TextProcessorsModal modal(nullptr,
        [&](textlt::ProcessorTarget target, std::string& text, std::string&) {
            Require(target == expected_target, "Read scope matches the target");
            text = target == textlt::ProcessorTarget::Paragraph ? "paragraph" : "selection";
            return true;
        },
        [&](textlt::ProcessorTarget target, const std::string& text, std::string&) {
            Require(target == expected_target, "Replacement scope matches the target");
            result = text;
            return true;
        });
    const auto path = textlt::TextParserManager::UserConfigDirectory() / "quick_text_commands.json";
    modal.OpenQuick(false);
    ftxui::Screen panel(80, 19);
    ftxui::Render(panel, modal.View()->Render());
    const auto row_text = [&](int y) {
        std::string row;
        for (int x = 1; x < panel.dimx() - 1; ++x) row += panel.PixelAt(x, y).character;
        return row;
    };
    for (int y = 13; y <= 17; ++y) {
        std::cerr << "Footer row " << y << " [" << row_text(y) << "]\n";
    }
    Require(row_text(13).find("Strip Markdown formatting") != std::string::npos,
        "All ten slots fit above the footer");
    Require(row_text(14).find("────") != std::string::npos &&
            row_text(15).find("Press 1") != std::string::npos &&
            row_text(16).find("────") != std::string::npos, "Status must appear between dividers");
    Require(row_text(17).find("Remove") != std::string::npos &&
            row_text(17).find("Close") != std::string::npos, "Actions must occupy the bottom row");
    const auto initial = textlt::LoadJsonValue(path);
    Require(initial.is_array() && initial.size() == 10, "Expected ten starter commands");
    for (const auto& slot : initial) Require(slot.is_object(), "Starter slot contains a command");
    modal.View()->OnEvent(ftxui::Event::Character('6'));
    Require(!modal.IsOpen() && result.find("selection") != std::string::npos &&
        result != "selection", "Starter bullet list transforms the selection");

    // Removing the starter set must leave a saved empty panel available for customization.
    modal.OpenQuick(false);
    for (char digit : std::string("1234567890")) {
        Click(modal, "Remove");
        modal.View()->OnEvent(ftxui::Event::Character(digit));
        modal.View()->OnEvent(ftxui::Event::Return);
    }
    modal.Close();
    modal.Open();
    Click(modal, "Add to Quick Panel");
    modal.View()->OnEvent(ftxui::Event::Character('1'));
    modal.Close();
    // Saving the same processor again must keep each slot's own settings.
    const auto user_config = textlt::TextParserManager::UserConfigFilePath();
    auto config = textlt::LoadJsonValue(user_config);
    config["parsers"][0]["params"][0]["default"] = "?";
    config["parsers"][0]["repeat_default"] = 3;
    Require(textlt::WriteJsonAtomically(user_config, config), "Save updated test processor");
    modal.Open();
    for (char digit : std::string("234567890")) {
        Click(modal, "Add to Quick Panel");
        modal.View()->OnEvent(ftxui::Event::Character(digit));
    }
    auto slots = textlt::LoadJsonValue(path);
    Require(slots.size() == 10 && slots.at(9).at("id") == "append", "Ten saved slots expected");
    Require(slots.at(0).at("params").at("suffix") == "!", "First slot retains its suffix");
    Require(slots.at(0).at("repeat") == 2, "First slot retains its repeat count");
    modal.Close();

    modal.OpenQuick(false);
    modal.View()->OnEvent(ftxui::Event::Character('1'));
    Require(!modal.IsOpen() && result == "selection!!", "Selection command appends the saved suffix twice");

    expected_target = textlt::ProcessorTarget::Paragraph;
    modal.OpenQuick(true);
    Click(modal, "Remove");
    modal.View()->OnEvent(ftxui::Event::Character('2'));
    modal.View()->OnEvent(ftxui::Event::Return);
    slots = textlt::LoadJsonValue(path);
    Require(!slots.at(0).is_null() && slots.at(1).is_null() && !slots.at(2).is_null(), "Removal preserves neighboring slot numbers");
    modal.View()->OnEvent(ftxui::Event::Character('0'));
    Require(!modal.IsOpen() && result == "paragraph???", "Slot ten applies its saved settings to the paragraph");
    fs::remove_all(root);
} catch (const std::exception& error) {
    std::cerr << "Quick panel test failed: " << error.what() << '\n';
    return 1;
}
