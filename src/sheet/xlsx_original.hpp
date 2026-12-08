#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

struct XlsxOriginal {
    struct Worksheet {
        std::string part;
        Sheet sheet;
        std::set<CellAddress> formulas;
    };

    const Worksheet* FindSheet(uint64_t id) const;

    std::string workbook;
    std::map<std::string, std::string> parts;
    std::vector<Worksheet> worksheets;
    bool contains_pivots = false;
};

} // namespace textlt
