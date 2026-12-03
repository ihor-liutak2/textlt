#include <iostream>
#include <cassert>
#include <string>
#include <stdexcept>

#include "editor/document_session.hpp"

namespace {

void TestProcessorUndoRedo() {
    textlt::DocumentSession session;
    std::string error;
    const auto check = [](bool condition) {
        if (!condition) throw std::runtime_error("JSON processor replacement undo/redo failed.");
    };

    session.LoadContent(R"({"z":[1],"a":true})", "test.json");
    check(session.ReplaceTextProcessorTargetText(true, R"({"z":[1,2],"a":true})", error));
    check(session.Undo() && session.ToContent() == R"({"z":[1],"a":true})");
    check(session.Redo() && session.ToContent() == R"({"z":[1,2],"a":true})");

    session.LoadContent(R"(before {"z":1} after)", "test.txt");
    session.SetSelectionAnchor(0, 7);
    session.SetCursorPosition(0, 14);
    session.SetSelectionActive(true);
    check(session.ReplaceTextProcessorTargetText(false, R"({"z":2})", error));
    check(session.ToContent() == R"(before {"z":2} after)");
    check(session.Undo() && session.ToContent() == R"(before {"z":1} after)");
    check(session.Redo() && session.ToContent() == R"(before {"z":2} after)");
}

} // namespace

int main() {
    textlt::DocumentSession session;
    session.LoadContent("First line\nSecond line\n\nThird paragraph", "test.txt");
    session.SetCursorPosition(1, 3);

    std::cerr << "Paragraph replacement\n";
    std::string paragraph;
    std::string error;
    assert(session.GetCurrentParagraphText(paragraph, error));
    assert(paragraph == "Second line");

    assert(session.ReplaceCurrentParagraphText("Edited paragraph", error));
    assert(session.ToContent() == "First line\nEdited paragraph\n\nThird paragraph");
    assert(session.Undo());
    assert(session.ToContent() == "First line\nSecond line\n\nThird paragraph");

    session.SetCursorPosition(2, 0);
    std::cerr << "Blank paragraph\n";
    error.clear();
    assert(!session.GetCurrentParagraphText(paragraph, error));
    assert(error.find("empty paragraph") != std::string::npos);

    TestProcessorUndoRedo();
    return 0;
}
