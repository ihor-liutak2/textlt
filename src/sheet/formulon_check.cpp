#include "formulon_check.hpp"
#include "formulon_workbook.hpp"
#include "pivot_calculation.hpp"

#include <c_api/formulon_c.h>

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>
#include <stdexcept>
#include <string>
#include <string_view>

namespace textlt {
namespace {

void CheckTextltPivotProjection() {
    Sheet source;
    source.LoadCell({0, 0}, {"Region"});
    source.LoadCell({0, 1}, {"Sales"});
    source.LoadCell({1, 0}, {"North"});
    source.LoadCell({1, 1}, {"3", Cell::Kind::Number});
    source.LoadCell({2, 0}, {"North"});
    source.LoadCell({2, 1}, {"4", Cell::Kind::Number});

    PivotFields fields;
    fields.values = 1;
    fields.summary = PivotSummary::Product;
    const CellRange range{{0, 0}, {2, 1}};
    fields.rows = 0;
    const auto by_row = CalculatePivot(source, range, fields);
    fields.rows.reset();
    fields.columns = 0;
    const auto by_column = CalculatePivot(source, range, fields);
    if (by_row.cells.at(1).at(1).text != "12" || by_column.cells.at(2).at(1).text != "12") {
        throw std::runtime_error("TextLT pivot projection returned an unexpected product.");
    }
}

void CheckPivotRoundTrip() {
    FormulonWorkbook workbook;
    RequireFormulon(fm_workbook_rename_sheet(workbook.Get(), 0, "Data"), "Rename source sheet");
    RequireFormulon(fm_sheet_set_text(workbook.Get(), 0, 0, 0, "Region"), "Write region header");
    RequireFormulon(fm_sheet_set_text(workbook.Get(), 0, 0, 1, "Sales"), "Write sales header");
    for (uint32_t row = 1; row <= 2; ++row) {
        RequireFormulon(fm_sheet_set_text(workbook.Get(), 0, row, 0, "North"), "Write region");
        RequireFormulon(fm_sheet_set_number(workbook.Get(), 0, row, 1, row * 10), "Write sales");
    }

    uint32_t cache = 0;
    RequireFormulon(fm_workbook_add_pivot_cache(workbook.Get(), 0, &cache), "Create pivot cache");
    const fm_pivot_worksheet_source_t source{sizeof(source), "A1:B3", "Data", nullptr};
    RequireFormulon(fm_workbook_set_pivot_cache_worksheet_source(workbook.Get(), cache, &source),
        "Set pivot source");
    RequireFormulon(fm_workbook_refresh_pivot_cache(workbook.Get(), cache), "Populate pivot cache");

    const fm_pivot_spec_t report{sizeof(report), "SalesByRegion", cache, 0, 4};
    size_t pivot = 0;
    RequireFormulon(fm_sheet_add_pivot(workbook.Get(), 0, &report, &pivot), "Create pivot");
    RequireFormulon(fm_sheet_set_pivot_field_axis(workbook.Get(), 0, pivot, 0, FM_PIVOT_AXIS_ROW),
        "Set row field");
    fm_pivot_data_field_t sales{};
    sales.struct_size = sizeof(sales);
    sales.field_index = 1;
    sales.aggregation = FM_PIVOT_AGGREGATION_SUM;
    size_t field = 0;
    RequireFormulon(fm_sheet_add_pivot_data_field(workbook.Get(), 0, pivot, &sales, &field), "Add sales total");
    sales.aggregation = FM_PIVOT_AGGREGATION_AVERAGE;
    RequireFormulon(fm_sheet_add_pivot_data_field(workbook.Get(), 0, pivot, &sales, &field), "Add average sales");

    FormulonWorkbook reloaded(workbook.SaveXlsx());

    const auto saved_pivot = reloaded.FindPivot(0, report.name);
    if (!saved_pivot) throw std::runtime_error("The saved pivot is missing.");

    const auto expect_totals = [&](double sum, double average) {
        const auto cells = reloaded.ReadPivot(0, *saved_pivot);
        for (const auto expected : {sum, average}) {
            const auto total = std::find_if(cells.begin(), cells.end(), [&](const auto& cell) {
                return cell.kind == FM_PIVOT_CELL_KIND_DATA && cell.number == expected;
            });
            if (total == cells.end()) {
                throw std::runtime_error("Missing pivot result " + std::to_string(expected));
            }
        }
    };
    expect_totals(30, 15);
    RequireFormulon(fm_sheet_set_number(reloaded.Get(), 0, 2, 1, 40), "Edit the saved source value");
    reloaded.RefreshPivot(0, *saved_pivot);
    expect_totals(50, 25);
}

} // namespace

bool CheckFormulon() {
    constexpr auto german_profile = "mac-365-de_DE";
    constexpr auto english_profile = "mac-365-en_US";
    constexpr std::string_view english = "=SUM(1.5,TRUE)";
    constexpr std::string_view german = "=SUMME(1,5;WAHR)";

    std::cout << "Formulon " << fm_get_version() << '\n';
    const char* result = nullptr;
    if (fm_localize_formula(english.data(), german_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon German localization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    const std::string localized(result);
    if (localized != german) {
        std::cerr << "Expected " << german << ", got " << localized << '\n';
        return false;
    }

    if (fm_canonicalize_formula(localized.c_str(), german_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon German canonicalization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    const std::string canonical(result);
    if (canonical != english) {
        std::cerr << "Expected " << english << ", got " << canonical << '\n';
        return false;
    }

    if (fm_localize_formula(canonical.c_str(), english_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon English localization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    if (result != english) {
        std::cerr << "Expected " << english << ", got " << result << '\n';
        return false;
    }

    std::cout << "Formula locale round trip passed: " << english << " -> " << localized
              << " -> " << result << '\n';
    try {
        CheckPivotRoundTrip();
        CheckTextltPivotProjection();
    } catch (const std::exception& error) {
        std::cerr << "Formulon pivot check failed: " << error.what() << '\n';
        return false;
    }
    std::cout << "Pivot creation, XLSX round trip, and source refresh passed.\n";
    return true;
}

bool CheckFormulonFile(const std::filesystem::path& path) {
    try {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Unable to open XLSX for Formulon");
        const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
        FormulonWorkbook workbook(bytes);
        const auto pivot_names = [](const FormulonWorkbook& book) {
            std::vector<std::pair<size_t, std::string>> pivots;
            size_t sheets = 0;
            RequireFormulon(fm_workbook_get_sheet_count(book.Get(), &sheets), "Count worksheets");
            for (size_t sheet = 0; sheet < sheets; ++sheet) {
                size_t count = 0;
                RequireFormulon(fm_sheet_get_pivot_count(book.Get(), sheet, &count), "Count pivots");
                for (size_t pivot = 0; pivot < count; ++pivot) {
                    const char* name = nullptr;
                    RequireFormulon(fm_sheet_get_pivot_name(book.Get(), sheet, pivot, &name), "Read pivot name");
                    pivots.emplace_back(sheet, name);
                }
            }
            std::sort(pivots.begin(), pivots.end());
            return pivots;
        };
        const auto before = pivot_names(workbook);
        const FormulonWorkbook reloaded(workbook.SaveXlsx());
        if (before != pivot_names(reloaded)) throw std::runtime_error("The saved workbook changed its pivot list");
        std::cout << "XLSX round trip retained " << before.size() << " pivot table(s).\n";
        return true;
    } catch (const std::exception& error) {
        std::cerr << "Formulon workbook check failed: " << error.what() << '\n';
        return false;
    }
}

}  // namespace textlt
