#include "sheet/spreadsheet_session.hpp"

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "parser/ast.h"
#include "parser/ref_transforms.h"

#include <stdexcept>
#include <utility>
#endif

namespace textlt {

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
namespace {

class ClipboardCopyTransform final : public formulon::parser::RefTransform {
public:
    ClipboardCopyTransform(int32_t rows, int32_t columns) : copy_(rows, columns) {}

    std::optional<formulon::parser::Reference> apply(const formulon::parser::Reference& ref) const override {
        return copy_.apply(ref);
    }

    const formulon::parser::AstNode* apply_external_ref(const formulon::parser::AstNode& node,
        formulon::Arena& arena) const override {
        using namespace formulon::parser;
        if (!node.as_external_ref_name().empty()) return &node;
        const auto& first = node.as_external_ref_cell();
        const auto& last = node.as_external_ref_cell_end();
        const auto shifted = apply_range(first, last);
        const auto path = node.as_external_ref_path();
        const auto book = node.as_external_ref_book();
        const auto sheet = node.as_external_ref_sheet();
        const auto sheet_end = node.as_external_ref_sheet_end();
        if (!shifted) return make_external_ref_error(arena, path, book, sheet, sheet_end);
        const auto& [new_first, new_last] = *shifted;
        if (new_first.row == first.row && new_first.col == first.col &&
            new_last.row == last.row && new_last.col == last.col) return &node;
        return make_external_ref(arena, path, book, sheet, sheet_end, new_first, new_last,
            node.as_external_ref_is_range());
    }

private:
    formulon::parser::CopyTransform copy_;
};

} // namespace

std::string ShiftCopiedFormula(std::string_view formula, CellAddress source, CellAddress destination) {
    if (formula.empty() || source == destination) return std::string(formula);
    const ClipboardCopyTransform transform(
        static_cast<int32_t>(destination.row) - static_cast<int32_t>(source.row),
        static_cast<int32_t>(destination.column) - static_cast<int32_t>(source.column));
    auto shifted = formulon::parser::rewrite_formula(formula, transform);
    if (shifted.error) throw std::runtime_error("Could not shift the copied formula's references.");
    return std::move(shifted.text);
}

#else

std::string ShiftCopiedFormula(std::string_view formula, CellAddress, CellAddress) {
    return std::string(formula);
}

#endif

} // namespace textlt
