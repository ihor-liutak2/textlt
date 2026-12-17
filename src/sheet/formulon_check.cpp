#include "sheet/spreadsheet_table.hpp"
#include "sheet/cell_visuals.hpp"
#include "formulon_check.hpp"
#include "formulon_graphics.hpp"
#include "sheet/chart_editor.hpp"
#include "graphics/renderer.hpp"
#include <c_api/parts/common.h>
#include <chart/chart_edit.h>
#include <drawing/shape_edit.h>
#include "formulon_workbook.hpp"
#include "pivot_calculation.hpp"

#include <c_api/formulon_c.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <utility>
#include <stdexcept>
#include <string>
#include <string_view>

namespace textlt {
namespace {

void Check(bool ok, const char* message) {
    std::cout << (ok ? "[PASS] " : "[FAIL] ") << message << std::endl;
    if (!ok) throw std::runtime_error(message);
}

void CheckTables() {
    SpreadsheetSession session;
    auto& view = session.At(0);
    view.SetCell({3, 1}, "Expense");
    view.SetCell({3, 2}, "Estimated");
    view.SetCell({3, 3}, "Actual");
    view.SetCell({3, 4}, "Date");
    view.SetCell({3, 5}, "DIFFERENCE");
    view.SetCell({4, 1}, "Utilities");
    view.SetCell({4, 2}, "30");
    view.SetCell({4, 3}, "20");
    view.SetCell({4, 4}, "45001");
    view.SetCell({5, 1}, "Rent");
    view.SetCell({5, 2}, "90");
    view.SetCell({5, 3}, "50");
    view.SetCell({5, 4}, "45000");
    view.SetCell({24, 1}, "Total");
    session.Synchronize();
    const CellAddress header{3, 5};
    const CellRange range({3, 1}, {24, 5});
    auto properties = ReadTableEdit(session, 0, range, header, false);
    properties.name = "OperatingExpenses";
    properties.style = "TableStyleMedium2";
    properties.totals = true;
    properties.formula = "=[@Estimated]-[@Actual]";
    auto insert = ApplyTableEdit(session, 0, properties);
    Check(session.At(0).filter_buttons.count(header), "F4 filter button present");
    session.SwapNativeSnapshot(insert.snapshot);
    Check(session.At(0).filter_buttons.empty(), "Undo insert table");
    session.SwapNativeSnapshot(insert.snapshot);
    const auto popup = [&](size_t col) { return ReadTableEdit(session, 0, range, {3, col}, true); };
    auto filter = popup(5);
    Check(filter.range.Last() == CellAddress{23, 5} && filter.values.count("40"), "Filter excludes totals and includes calculated values");
    Check(EvaluateVisuals(session, 0, range).at(header).fill.has_value(), "Built-in table style");
    filter.action = TableAction::Descending;
    auto sort = ApplyTableEdit(session, 0, filter);
    Check(session.At(0).TextAt({4, 1}) == "Rent" && session.At(0).TextAt({4, 5}) == "40" &&
        session.At(0).TextAt({24, 1}) == "Total", "Sort moves complete rows");
    session.SwapNativeSnapshot(sort.snapshot);
    Check(session.At(0).TextAt({4, 1}) == "Utilities", "Undo table sort");
    auto names = popup(1);
    names.values[""] = false;
    ApplyTableEdit(session, 0, names);
    Check(session.At(0).hidden_rows.size() == 18, "Filter blanks");
    filter.action = TableAction::Compare;
    filter.comparison = 4;
    filter.operand = "15";
    ApplyTableEdit(session, 0, filter);
    Check(session.At(0).hidden_rows.size() == 19 && session.At(0).hidden_rows.count(4), "Compound filter");
    filter.action = TableAction::Clear;
    ApplyTableEdit(session, 0, filter);
    Check(session.At(0).hidden_rows.size() == 18, "Clear one filter");
    auto date = popup(4);
    date.action = TableAction::Compare;
    date.comparison = 2;
    date.operand = "2023-03-16";
    ApplyTableEdit(session, 0, date);
    Check(session.At(0).hidden_rows.count(4) && !session.At(0).hidden_rows.count(5), "Date filter");
    date.action = TableAction::Clear;
    ApplyTableEdit(session, 0, date);
    names.action = TableAction::Compare;
    names.comparison = 6;
    names.operand = "ent";
    ApplyTableEdit(session, 0, names);
    Check(session.At(0).hidden_rows.size() == 19 && !session.At(0).hidden_rows.count(5), "Text filter");
    properties = ReadTableEdit(session, 0, range, header, false);
    properties.name = "Costs";
    fm_dxf_t dxf{};
    dxf.has_fill = 1;
    dxf.fill.pattern = FM_FILL_PATTERN_SOLID;
    dxf.fill.background.kind = FM_COLOR_KIND_RGB;
    dxf.fill.background.argb = 0xff94ab75;
    fm_table_style_element_t element{FM_TABLE_STYLE_ELEMENT_TYPE_HEADER_ROW, 1, 1, 0};
    RequireFormulon(fm_workbook_add_dxf(session.Native().Get(), &dxf, &element.dxf_index), "Add header fill");
    fm_table_style_t style{sizeof(style)};
    style.name = "Monthly Budget";
    style.table = FM_TRISTATE_TRUE;
    style.elements = &element;
    style.element_count = 1;
    RequireFormulon(fm_workbook_set_table_style(session.Native().Get(), &style), "Add custom table style");
    properties.style = style.name;
    ApplyTableEdit(session, 0, properties);
    auto reloaded = SpreadsheetSession::LoadXlsx(session.SaveXlsx());
    const auto saved = ReadTableEdit(reloaded, 0, range, header, false);
    Check(saved.name == "Costs" && saved.style == properties.style && !saved.formula.empty() &&
        saved.totals && reloaded.At(0).filter_buttons.at({3, 1}), "Native table metadata preserved");
    Check(EvaluateVisuals(reloaded, 0, range).at(header).fill == 0x94ab75, "Custom table header fill");
    fm_auto_filter_t native{sizeof(native)};
    native.range = {3, 1, 23, 5};
    fm_filter_column_t hidden{};
    hidden.column_offset = 4;
    hidden.hidden_button = 1;
    native.columns = &hidden;
    native.column_count = 1;
    RequireFormulon(fm_sheet_set_table_auto_filter(reloaded.Native().Get(), 0, 0, &native), "Hide dropdown");
    reloaded.ReadNative();
    Check(!reloaded.At(0).filter_buttons.count(header), "Hidden button excluded from hit testing");
    auto resize = saved;
    resize.totals = false;
    ApplyTableEdit(reloaded, 0, resize);
    resize = ReadTableEdit(reloaded, 0, range, header, false);
    Check(!resize.totals && resize.range.Last().row == 23, "Remove totals row");
    resize.range = CellRange({3, 1}, {25, 5});
    ApplyTableEdit(reloaded, 0, resize);
    Check(ReadTableEdit(reloaded, 0, range, header, false).range.Last().row == 25, "Resize table");
    resize.headers = false;
    ApplyTableEdit(reloaded, 0, resize);
    Check(reloaded.At(0).filter_buttons.empty(), "Headerless table hides dropdowns");
}

// Trace the C API separately from the grid projection. A missing native match,
// a wrong bucket and a rendering error should be distinguishable in CI.
void LogVisualRule(const SpreadsheetSession& session, const VisualMap& projected) {
    auto* book = session.Native().Get();
    size_t rules = 0;
    RequireFormulon(fm_sheet_get_cf_rule_count(book, 0, &rules), "Count diagnostic rules");
    for (size_t index = 0; index < rules; ++index) {
        fm_cf_rule_t rule{sizeof(rule)};
        RequireFormulon(fm_sheet_get_cf_rule_at(book, 0, index, &rule), "Inspect conditional formatting rule");
        std::cout << "[CF] rule=" << index << " type=" << rule.type << " priority=" << rule.priority
                  << " stop=" << rule.stop_if_true << " ranges=" << rule.range_count
                  << " formula=" << std::quoted(rule.formula1 ? rule.formula1 : "") << '\n';
        if (rule.has_icon_set) {
            std::cout << "[CF] icon_set=" << rule.icon_set << " reverse=" << rule.icon_set_reverse
                      << " percent=" << rule.icon_set_percent << " thresholds=" << rule.icon_set_threshold_count << '\n';
            const auto log_threshold = [](const char* name, const fm_cfvo_t& threshold) {
                std::cout << "[CF] " << name << " type=" << threshold.type << " gte=" << threshold.gte
                          << " value=" << std::quoted(threshold.value ? threshold.value : "") << '\n';
            };
            if (rule.has_icon_set_floor) log_threshold("floor", rule.icon_set_floor);
            for (uint32_t i = 0; i < rule.icon_set_threshold_count; ++i)
                log_threshold("cutoff", rule.icon_set_thresholds[i]);
        }
    }
    for (size_t row = 0; row < 4; ++row) {
        const CellAddress address{row, 0};
        const auto& cell = session.At(0).CellAt(address);
        std::cout << "[CF] " << PivotAddress(address) << " value=" << std::quoted(cell.text)
                  << " formula=" << std::quoted(cell.formula);
        if (const auto it = projected.find(address); it != projected.end()) {
            const auto& v = it->second;
            std::cout << " icon=" << std::quoted(v.icon) << " bytes=" << v.icon.size()
                      << " bar=" << v.bar << " axis=" << v.axis << " fill=";
            if (v.fill) std::cout << '#' << std::hex << *v.fill << std::dec;
            else std::cout << "none";
        } else std::cout << " no projected visual";
        std::cout << '\n';
    }
    fm_cell_rect_t range{0, 0, 3, 2};
    fm_cf_results_t* raw = nullptr;
    RequireFormulon(fm_sheet_evaluate_cf_range(book, 0, &range, nullptr, &raw), "Evaluate diagnostic range A1:C4");
    std::unique_ptr<fm_cf_results_t, decltype(&fm_cf_results_destroy)> results(raw, fm_cf_results_destroy);
    size_t count = 0;
    RequireFormulon(fm_cf_results_get_cell_count(raw, &count), "Count CF results");
    std::cout << "[CF native] A1:C4 matched_cells=" << count << '\n';
    for (size_t i = 0; i < count; ++i) {
        uint32_t row = 0, col = 0;
        size_t matches = 0;
        RequireFormulon(fm_cf_results_get_cell_at(raw, i, &row, &col, &matches), "Read CF result");
        for (size_t j = 0; j < matches; ++j) {
            fm_cf_match_info_t m{sizeof(m)};
            RequireFormulon(fm_cf_results_get_match_at(raw, i, j, &m), "Read CF match");
            std::cout << "[CF native] " << PivotAddress({row, col}) << " match=" << j << " kind=" << m.kind;
            if (m.kind == FM_CF_MATCH_KIND_ICON_SET)
                std::cout << " icon_set=" << m.icon_set << " icon_index=" << int(m.icon_index);
            std::cout << '\n';
        }
    }
    std::cout.flush();
}

void CheckCellVisuals() {
    SpreadsheetSession session;
    auto& sheet = session.At(0);
    sheet.SetCell({0,0}, "-2");
    sheet.SetCell({1,0}, "4");
    sheet.SetCell({2,0}, "4");
    sheet.SetCell({3,0}, "=A2*3");
    session.Synchronize();
    const CellRange view{{0,0},{3,2}};
    auto values = [&] { return EvaluateVisuals(session, 0, view); };
    const auto apply = [&](VisualSpec spec, VisualAction action = VisualAction::Apply) {
        std::cout << "[visual] action=" << int(action) << " spark=" << spec.spark
                  << " type=" << spec.type << " range=" << spec.range << " destination=" << spec.destination
                  << " op=" << spec.op << " first=" << std::quoted(spec.first) << " second=" << std::quoted(spec.second)
                  << " rank=" << spec.rank << " reverse=" << spec.reverse << " stop=" << spec.stop << std::endl;
        VisualChange edit{spec, action, {}};
        ReplayVisual(session, 0, edit);
        return edit;
    };
    VisualSpec spark;
    spark.spark = spark.markers = spark.axis = true;
    spark.range = "A1:A4";
    for (int i = 0; i < 3; ++i) {
        spark.destination = PivotAddress({size_t(i),1});
        spark.type = i;
        apply(spark);
        auto map = values();
        const auto& plot = map.at({size_t(i),1}).plot.value();
        Check(plot.type == i && plot.values.back() == 12 && plot.axis, "Sparkline source or type");
        auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(10), ftxui::Dimension::Fixed(1));
        ftxui::Render(screen, DrawSpark(plot, 10));
        Check(screen.ToString().find_first_not_of(' ') != std::string::npos, "Sparkline renders visible content");
    }
    auto first = ListVisuals(session, 0, true).at(0);
    first.minimum = "-10";
    first.maximum = "30";
    first.rgb = "349875";
    first.destination = "C1";
    auto edit = apply(first);
    Check(values().at({0,2}).plot->series == 0x349875, "Sparkline edit");
    ReplayVisual(session, 0, edit);
    Check(values().count({0,1}), "Undo sparkline edit");
    ReplayVisual(session, 0, edit);
    Check(values().count({0,2}), "Redo sparkline edit");
    VisualSpec rule;
    rule.range = "A1:A4";
    rule.first = "5";
    rule.rank = "1";
    for (int type : {0, 1, 5, 16, 2, 3, 4}) {
        rule.type = type;
        rule.first = type == 0 ? "=A1>5" : "5";
        auto add = apply(rule);
        auto map = values();
        LogVisualRule(session, map);
        if (type == 3) Check(map[{3,0}].bar > 0 && map[{0,0}].bar < 0, "Signed data bars");
        else if (type == FM_CF_RULE_TYPE_ICON_SET) {
            constexpr const char* expected[] = {"↓ ", "→ ", "→ ", "↑ "};
            for (size_t row = 0; row < std::size(expected); ++row) {
                const auto& actual = map[{row, 0}].icon;
                std::cout << "[icon] A" << row + 1 << " expected=" << std::quoted(expected[row])
                          << " actual=" << std::quoted(actual) << std::endl;
                if (actual != expected[row])
                    throw std::runtime_error("Icon buckets at A" + std::to_string(row + 1) +
                        ": expected '" + expected[row] + "', got '" + actual + "'");
            }
        }
        else if (type == 2) Check(map[{3,0}].fill != map[{0,0}].fill, "Color scale");
        else if (type == 16) Check(map[{1,0}].fill && !map[{3,0}].fill, "Duplicate rule");
        else Check(map[{3,0}].fill && !map[{1,0}].fill, "Comparison, formula or rank rule");
        ReplayVisual(session, 0, add);
        Check(ListVisuals(session, 0, false).empty(), "Undo formatting creation");
    }
    rule.type = 1;
    rule.stop = true;
    apply(rule);
    rule.stop = false;
    rule.type = 4;
    apply(rule);
    Check(values()[{3,0}].icon.empty(), "Stop if true");
    auto move = apply(ListVisuals(session, 0, false).back(), VisualAction::Raise);
    Check(!values()[{3,0}].icon.empty(), "Priority move");
    ReplayVisual(session, 0, move);
    auto comparison = ListVisuals(session, 0, false).front();
    comparison.first = "3";
    apply(comparison);
    Check(values()[{1,0}].fill.has_value(), "Edited value rule");
    session.At(0).SetCell({1,0}, "1");
    session.Synchronize();
    session.Recalculate();
    Check(values().at({0,2}).plot->values.back() == 3 && !values()[{3,0}].fill, "Recalculated visuals");
    auto loaded = SpreadsheetSession::LoadXlsx(session.SaveXlsx());
    Check(ListVisuals(loaded, 0, true).size() == 3 && ListVisuals(loaded, 0, false).size() == 2 &&
        EvaluateVisuals(loaded, 0, view).at({0,2}).plot->series == 0x349875, "Visual XLSX round trip");
    const auto imported = ListVisuals(loaded, 0, true).at(0);
    Check(imported.minimum == "-10" && imported.maximum == "30", "Custom sparkline axes");
    // A property outside the editor must survive an edit and a second save.
    auto* native = loaded.Native().Get();
    fm_sparkline_group_t group{};
    group.struct_size = sizeof(group);
    RequireFormulon(fm_sheet_get_sparkline_group_at(native, 0, 0, &group), "Read imported sparkline");
    fm_sparkline_group_patch_t patch{};
    patch.struct_size = sizeof(patch);
    patch.high_op = FM_PATCH_OP_SET;
    patch.high = 1;
    RequireFormulon(fm_sheet_update_sparkline_group(native, 0, group.id, &patch), "Set high marker");
    VisualChange update{imported, VisualAction::Apply, {}};
    update.spec.markers = false;
    ReplayVisual(loaded, 0, update);
    auto saved = SpreadsheetSession::LoadXlsx(loaded.SaveXlsx());
    RequireFormulon(fm_sheet_get_sparkline_group_at(saved.Native().Get(), 0, 0, &group), "Read high marker");
    Check(group.high && !group.markers, "Preserve unsupported sparkline properties");
    auto remove = apply(ListVisuals(session, 0, false).front(), VisualAction::Remove);
    Check(ListVisuals(session, 0, false).size() == 1, "Delete formatting rule");
    ReplayVisual(session, 0, remove);
    Check(ListVisuals(session, 0, false).size() == 2, "Undo formatting deletion");
    VisualSpec extra;
    extra.range = "A1:A4";
    extra.type = FM_CF_RULE_TYPE_TOP10;
    extra.bottom = true;
    extra.rank = "1";
    auto bottom = apply(extra);
    Check(values()[{0,0}].fill.has_value(), "Bottom values");
    ReplayVisual(session, 0, bottom);
    extra.type = FM_CF_RULE_TYPE_CELL_IS;
    extra.op = FM_COMPARISON_OPERATOR_BETWEEN;
    extra.first = "0";
    extra.second = "2";
    apply(extra);
    Check(values()[{1,0}].fill && !values()[{0,0}].fill, "Between comparison");
    auto icon = ListVisuals(session, 0, false).at(1);
    icon.icons = 1;
    apply(icon);
    auto symbols = values();
    LogVisualRule(session, symbols);
    Check(symbols[{0,0}].icon == "✗ ", "Edit icon set");
    for (auto type : {FM_CF_RULE_TYPE_COLOR_SCALE, FM_CF_RULE_TYPE_DATA_BAR,
            FM_CF_RULE_TYPE_DUPLICATE_VALUES, FM_CF_RULE_TYPE_EXPRESSION}) {
        extra.type = type;
        extra.first = "=A1<0";
        apply(extra);
    }
    auto all = SpreadsheetSession::LoadXlsx(session.SaveXlsx());
    Check(ListVisuals(all, 0, false).size() == 7, "All conditional types round trip");
    auto map = EvaluateVisuals(all, 0, view);
    LogVisualRule(all, map);
    Check(map[{0,0}].bar < 0 && map[{0,0}].icon == "✗ ", "Round-trip bar and icon rendering");
    std::cout << "Native sparkline and formatting checks passed.\n";
}

void CheckChartEditor() {
    namespace fm = formulon;
    FormulonWorkbook book;
    auto& native = *book.Get();
    RequireFormulon(fm_sheet_set_text(&native, 0, 0, 0, "Year"), "Write categories");
    RequireFormulon(fm_sheet_set_text(&native, 0, 0, 1, "Sales"), "Write header");
    for (uint32_t i = 1; i <= 4; ++i) {
        RequireFormulon(fm_sheet_set_number(&native, 0, i, 0, 2000+i), "Write X");
        RequireFormulon(fm_sheet_set_number(&native, 0, i, 1, i*10), "Write Y");
    }
    const CellRange range{{0,0},{4,1}};
    {
        ChartEditor editor(native,0,0,range);
        editor.settings.header_row = 1;
        editor.settings.header_column = 2;
        editor.settings.direction = 1;
        editor.Preview(native);
        if (editor.series.size() != 2) throw std::runtime_error("Missing numeric series");
        editor.settings.type = 5;
        editor.Preview(native);
        if (editor.series.size() != 1 || editor.series.front().fields.categories.empty())
            throw std::runtime_error("Scatter did not re-split XY data");
        editor.series.front().fields.color = "8833AA";
        auto created = editor.Apply(native);
        ChartEditor properties(native,0,created.id,range);
        properties.Preview(native);
        if (properties.series.front().fields.color != "8833AA")
            throw std::runtime_error("Scatter marker color was lost");
        properties.settings.type = 0;
        properties.settings.range = "B2:B4";
        properties.settings.header_row = 2;
        properties.settings.header_column = 2;
        properties.Preview(native);
        properties.series.push_back({{}, {"Cost", "", "A2:A4", "CC5555"},false,true});
        properties.Apply(native);
        ChartEditor updated(native,0,created.id,range);
        updated.Preview(native);
        if (updated.series.size() != 2) throw std::runtime_error("Failed to add a series");
        updated.series[0].removed = true;
        updated.Apply(native);
        auto data = fm::get_chart_data(*native.wb,0,created.id);
        if (!data || data.value().series.size() != 1 || data.value().series[0].points.size() != 3 ||
            data.value().series[0].points.front().value != 2001)
            throw std::runtime_error("Series edit dropped the wrong source");
        const auto before = CaptureChart(native,0,created.id);
        ChartEditor invalid(native,0,created.id,range);
        invalid.settings.title = "Not committed";
        invalid.settings.range = "#REF!";
        try {
            invalid.Apply(native);
            throw std::logic_error("Invalid range accepted");
        } catch (const std::runtime_error&) {}
        if (before.snapshot != CaptureChart(native,0,created.id).snapshot)
            throw std::runtime_error("Invalid chart edit changed workbook");
        DeleteChart(native,0,created.id);
    }
    for (int type = 0; type < 7; ++type) {
        ChartEditor create(native,0,0,range);
        auto& s = create.settings;
        if (s.range != "A1:B5") throw std::runtime_error("Chart selection mismatch");
        s.type = type;
        s.title = "Forecast";
        s.header_row = s.header_column = 1;
        s.direction = 1;
        s.anchor = "D3";
        s.width = "350";
        s.height = "200";
        s.hole = "65";
        s.legend = 4;
        graphics::Document preview;
        preview.Add(create.Preview(native));
        auto canvas = graphics::Render(preview,graphics::Viewport::Fit(50,16,preview.Layers().front().box));
        if (!SheetCharts(native,0).empty() || create.series.size() != 1 || canvas.width() != 100)
            throw std::runtime_error("Invalid chart preview");
        auto insert = create.Apply(native);
        auto id = insert.id;
        auto model = fm::get_chart(*native.wb,0,id);
        if (!model || model.value().title.text != "Forecast" || model.value().from.col != 3 ||
            model.value().from.row != 2 || model.value().legend.position != fm::ChartLegendPosition::kRight)
            throw std::runtime_error("Chart creation failed");
        ReplayChart(native,0,insert);
        if (!SheetCharts(native,0).empty()) throw std::runtime_error("Undo insert failed");
        ReplayChart(native,0,insert);
        FormulonWorkbook imported(book.SaveXlsx());
        auto& loaded = *imported.Get();
        ChartEditor edit(loaded,0,id,range);
        if (edit.settings.type != type) throw std::runtime_error("XLSX chart type changed");
        edit.settings.title = "Annual sales";
        edit.settings.type = 2;
        edit.settings.legend = 2;
        edit.settings.horizontal = "Years";
        edit.settings.vertical = "USD";
        edit.settings.background = "123456";
        edit.settings.anchor = "F4";
        edit.settings.width = "400";
        edit.Preview(loaded);
        edit.series.at(0).fields.color = "45CCAA";
        edit.series.at(0).fields.name = "Revenue";
        edit.series.at(0).fields.values = "B2:B4";
        edit.series.at(0).fields.categories = "A2:A4";
        const auto before = CaptureChart(loaded,0,id);
        const auto projected = edit.Preview(loaded);
        if (CaptureChart(loaded,0,id).snapshot != before.snapshot ||
            std::get<graphics::Chart>(projected.content).series.front().points.size() != 3)
            throw std::runtime_error("Draft changed the workbook or ignored series");
        auto change = edit.Apply(loaded);
        ReplayChart(loaded,0,change);
        if (CaptureChart(loaded,0,id).snapshot != before.snapshot)
            throw std::runtime_error("Chart undo did not restore original parts");
        ReplayChart(loaded,0,change);
        FormulonWorkbook saved(imported.SaveXlsx());
        auto& final = *saved.Get();
        ChartEditor verify(final,0,id,range);
        verify.Preview(final);
        if (verify.settings.type != 2 || verify.settings.title != "Annual sales" || verify.settings.legend != 2 ||
            verify.settings.vertical != "USD" || verify.settings.horizontal != "Years" ||
            verify.settings.anchor != "F4" || verify.settings.width != "400" || verify.settings.background != "123456" ||
            verify.series.front().fields.color != "45CCAA" || verify.series.front().fields.name != "Revenue")
            throw std::runtime_error("Chart edit round trip failed for type " + std::to_string(type));
        auto deletion = DeleteChart(native,0,id);
        ReplayChart(native,0,deletion);
        if (SheetCharts(native,0).size() != 1) throw std::runtime_error("Undo delete failed");
        ReplayChart(native,0,deletion);
    }
}

void CheckDrawingRoundTrip() {
    namespace fm = formulon;
    FormulonWorkbook book;
    auto& wb = *book.Get()->wb;
    fm::ShapeSpec shape;
    shape.fields = fm::shape_field::kPrst | fm::shape_field::kAnchor | fm::shape_field::kText |
        fm::shape_field::kRotation;
    shape.prst = "diamond";
    shape.text = "Result";
    shape.rotation = 1800000;
    shape.to = {3, 2};
    auto id = fm::insert_shape(wb, 0, shape);
    if (!id) throw std::runtime_error("Cannot insert test drawing");
    shape.prst = "star5";
    if (!fm::insert_shape(wb, 0, shape)) throw std::runtime_error("Cannot insert unsupported preset");
    for (uint32_t row = 0; row < 3; ++row)
        RequireFormulon(fm_sheet_set_number(book.Get(), 0, row, 0, row + 1), "Set chart values");
    fm::ChartInsertOptions chart;
    chart.source = "A1:A3";
    chart.title = "Trend";
    chart.header_row = fm::ChartHeaderMode::kNo;
    chart.header_column = fm::ChartHeaderMode::kNo;
    chart.direction = fm::ChartSeriesDirection::kColumns;
    auto chart_id = fm::insert_chart(wb, 0, chart);
    if (!chart_id) throw std::runtime_error("Cannot insert test chart");
    auto session = SpreadsheetSession::LoadXlsx(book.SaveXlsx());
    auto& native = *session.Native().Get();
    if (!AdjustDrawing(native, 0, id.value(), 1, 0, false) ||
        !AdjustDrawing(native, 0, id.value(), 0, 1, true) ||
        AdjustDrawing(native, 0, id.value(), 0, -1, false))
        throw std::runtime_error("Drawing anchor adjustment failed");
    session.At(0).SetCell({1, 0}, "42");
    session.Synchronize();
    FormulonWorkbook reload(session.SaveXlsx());
    const DrawingAxis columns{0, {20, 30, 20, 20}}, rows{0, {8, 8, 8, 8}};
    auto scene = SheetGraphics(*reload.Get(), 0, columns, rows);
    const auto& objects = scene.Layers();
    if (objects.size() != 3 || objects[0].id != id.value() || objects[0].box.x != 20 ||
        objects[0].box.width != 50 || objects[0].box.height != 32 || objects[0].rotation != 30 ||
        objects[0].text.value != "Result" || objects[1].text.value.find("[Unsupported]") != 0)
        throw std::runtime_error("Drawing projection changed");
    auto shapes = fm::list_shapes(*reload.Get()->wb, 0);
    if (!shapes || shapes.value().size() != 2 || shapes.value()[1].prst != "star5")
        throw std::runtime_error("Unsupported shape was lost");
    auto plot = std::get_if<graphics::Chart>(&objects[2].content);
    if (!plot || plot->plot != graphics::Plot::Column || plot->series.size() != 1 ||
        plot->series[0].points.size() != 3 || !plot->series[0].points[1] || plot->series[0].points[1]->y != 42)
        throw std::runtime_error("Chart did not resolve updated source");
}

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
    const auto preview = PreviewPivot(source, range, fields, nullptr);
    if (preview.size() < 2 || preview[1].size() < 2 || preview[1][1].text != "12") {
        throw std::runtime_error("TextLT pivot projection returned an unexpected product.");
    }
}

void CheckWorkbookCalculationAndFormat() {
    SpreadsheetSession session;
    session.Synchronize();
    auto& sheet = session.At(0);
    sheet.SetCell({0, 0}, "2");
    sheet.SetCell({0, 1}, "=A1*3");
    sheet.SetCellFormat({0, 1}, PresetFormat(NumberFormatCategory::Number), false);
    sheet.SetCellWrap({0, 1}, true);
    sheet.SetCellBorder({0, 1}, CellSide::Top, {FM_BORDER_STYLE_DOUBLE, 0xFF114477});
    sheet.MergeCells({{0, 1}, {0, 2}}, false);
    session.Synchronize();
    const auto& result = session.At(0).CellAt({0, 1});
    if (result.text != "6" || result.display != "6.00") throw std::runtime_error("Automatic formula result is wrong.");

    auto* native = session.Native().Get();
    RequireFormulon(fm_workbook_set_calc_mode(native, FM_CALC_MODE_MANUAL), "Set manual calculation");
    RequireFormulon(fm_workbook_set_calc_on_save(native, 0), "Disable save-time calculation");
    session.At(0).SetCell({0, 0}, "7");
    session.Synchronize();
    auto loaded = SpreadsheetSession::LoadXlsx(session.SaveXlsx());
    int32_t mode = 0;
    RequireFormulon(fm_workbook_get_calc_mode(loaded.Native().Get(), &mode), "Read saved calculation mode");
    const auto& restored = loaded.At(0);
    const auto& cell = restored.CellAt({0, 1});
    if (mode != FM_CALC_MODE_MANUAL || cell.text != "6" || cell.formula != "=A1*3" || !cell.layout.wrap ||
        !(restored.ContentAddress({0, 2}) == CellAddress{0, 1}) ||
        !(restored.BorderAt({0, 1}, CellSide::Top) == CellBorder{FM_BORDER_STYLE_DOUBLE, 0xFF114477})) {
        throw std::runtime_error("Manual calculation, merged range or cell styles changed after reopening XLSX.");
    }
}

void CheckVisibleRowHeight() {
    SpreadsheetSession session;
    session.Synchronize();
    fm_sheet_format_defaults_patch_t patch{};
    patch.struct_size = sizeof(patch);
    patch.default_row_height_pt_op = patch.zero_height_op = FM_PATCH_OP_SET;
    patch.default_row_height_pt = 24;
    patch.zero_height = 1;
    RequireFormulon(fm_sheet_update_format_defaults(session.Native().Get(), 0, &patch), "Set hidden row defaults");
    auto loaded = SpreadsheetSession::LoadXlsx(session.SaveXlsx());
    fm_sheet_format_defaults_t defaults{};
    defaults.struct_size = sizeof(defaults);
    RequireFormulon(fm_sheet_get_format_defaults(loaded.Native().Get(), 0, &defaults), "Read hidden row defaults");
    if (!defaults.custom_height || defaults.effective_default_row_height_pt != 0 ||
        loaded.At(0).row_heights.DefaultFileSize() != 24) {
        throw std::runtime_error("Hidden rows lost their visible height or custom flag.");
    }
}

void CheckCircularCalculation() {
    SpreadsheetSession session;
    session.At(0).SetCell({0, 0}, "=B1");
    session.At(0).SetCell({0, 1}, "=A1");
    session.At(0).SetCell({0, 2}, "=B1+1");
    session.Synchronize();
    if (session.Recalculate().circular_cells != 2 || session.At(0).CellAt({0, 0}).text != "0" ||
        session.At(0).CellAt({0, 2}).text != "0") {
        throw std::runtime_error("A circular reference should hold its readers without counting them as cyclic.");
    }
    session.At(0).SetCell({0, 0}, "5");
    session.Synchronize();
    if (session.At(0).CellAt({0, 2}).text != "6") throw std::runtime_error("Cycle reader stayed frozen.");

    auto* book = session.Native().Get();
    fm_iterative_settings_patch_t patch{};
    patch.struct_size = sizeof(patch);
    patch.enabled_op = patch.max_iterations_op = FM_PATCH_OP_SET;
    patch.enabled = 1;
    patch.max_iterations = 1;
    RequireFormulon(fm_workbook_update_iterative(book, &patch), "Enable single-step iteration");
    RequireFormulon(fm_workbook_set_calc_mode(book, FM_CALC_MODE_AUTO_NO_TABLE), "Set automatic mode");
    session.At(0).SetCell({1, 0}, "=A2+1");
    session.Synchronize();
    const auto expect = [&](int value) {
        const auto& actual = session.At(0).CellAt({1, 0}).text;
        if (actual != std::to_string(value)) {
            throw std::runtime_error("Expected iteration " + std::to_string(value) + ", got " + actual);
        }
    };
    expect(1);
    session.At(0).SetCell({0, 0}, "7");
    session.At(0).SetCell({0, 3}, "8");
    session.Synchronize();
    expect(2);
    session.SaveXlsx();
    expect(2);
    int32_t mode = 0;
    RequireFormulon(fm_workbook_get_calc_mode(book, &mode), "Read restored mode");
    if (mode != FM_CALC_MODE_AUTO_NO_TABLE) throw std::runtime_error("Automatic mode changed.");
    session.Recalculate();
    expect(3);
    RequireFormulon(fm_workbook_set_calc_mode(book, FM_CALC_MODE_MANUAL), "Set manual mode");
    RequireFormulon(fm_workbook_set_calc_on_save(book, 1), "Enable calculation on save");
    session.At(0).SetCell({0, 0}, "9");
    session.Synchronize();
    expect(3);
    session.SaveXlsx();
    expect(3);
    if (session.At(0).CellAt({0, 2}).text != "10") throw std::runtime_error("Dirty reader missed save.");
    session.Recalculate();
    expect(4);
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

    PivotEdit edit;
    edit.page = PivotEdit::Page::Layout;
    edit.settings = reloaded.ReadPivotSettings(0, *saved_pivot);
    edit.settings.layout = FM_PIVOT_REPORT_LAYOUT_TABULAR;
    edit.settings.row_totals = false;
    reloaded.EditPivot(0, *saved_pivot, edit);
    auto settings = reloaded.ReadPivotSettings(0, *saved_pivot);
    if (settings.layout != FM_PIVOT_REPORT_LAYOUT_TABULAR || settings.row_totals) {
        throw std::runtime_error("Pivot layout or grand-total changes were not applied.");
    }
    edit = {};
    edit.page = PivotEdit::Page::Calculated;
    edit.calculated_name = "DoubleSales";
    edit.calculated_formula = "=Sales*2";
    reloaded.EditPivot(0, *saved_pivot, edit);
    settings = reloaded.ReadPivotSettings(0, *saved_pivot);
    if (settings.values.size() != 3 || settings.fields.back().calculated_formula.empty()) {
        throw std::runtime_error("The calculated pivot field is missing.");
    }

    fm_pivot_data_field_t measure{};
    measure.struct_size = sizeof(measure);
    RequireFormulon(fm_sheet_get_pivot_data_field_at(reloaded.Get(), 0, *saved_pivot, 0, &measure), "Read measure");
    measure.number_format = "0.00";
    RequireFormulon(fm_sheet_set_pivot_data_field(reloaded.Get(), 0, *saved_pivot, 0, &measure), "Format measure");

    fm_pivot_filter_t filter{};
    filter.struct_size = sizeof(filter);
    filter.field_index = 0;
    filter.kind = FM_PIVOT_FILTER_KIND_VALUE_GREATER_THAN;
    filter.value_kind = FM_PIVOT_FILTER_OPERAND_KIND_INT;
    filter.value_int = 0;
    filter.value_high_kind = FM_PIVOT_FILTER_OPERAND_KIND_ABSENT;
    size_t filter_index = 0;
    RequireFormulon(fm_sheet_add_pivot_filter(reloaded.Get(), 0, *saved_pivot, &filter, &filter_index), "Filter by measure");

    edit = {};
    edit.settings = reloaded.ReadPivotSettings(0, *saved_pivot);
    std::swap(edit.settings.values[0], edit.settings.values[1]);
    edit.settings.values.pop_back();
    reloaded.EditPivot(0, *saved_pivot, edit);

    FormulonWorkbook reordered(reloaded.SaveXlsx());
    const auto reordered_pivot = *reordered.FindPivot(0, report.name);
    RequireFormulon(fm_sheet_get_pivot_data_field_at(reordered.Get(), 0, reordered_pivot, 1, &measure),
        "Read reordered measure");
    RequireFormulon(fm_sheet_get_pivot_filter_at(reordered.Get(), 0, reordered_pivot, 0, &filter),
        "Read filter on reordered measure");
    if (std::string_view(measure.name) != "Sum of Sales" || !measure.number_format ||
        std::string_view(measure.number_format) != "0.00" || filter.data_field_index != 1) {
        throw std::runtime_error("Reordering pivot measures changed their format or filter.");
    }

    edit.settings = reordered.ReadPivotSettings(0, reordered_pivot);
    edit.settings.values.pop_back();
    reordered.EditPivot(0, reordered_pivot, edit);
    size_t filters = 0;
    RequireFormulon(fm_sheet_get_pivot_filter_count(reordered.Get(), 0, reordered_pivot, &filters),
        "Count filters after removing a measure");
    const auto remaining = reordered.ReadPivotSettings(0, reordered_pivot);
    if (filters != 0 || remaining.values.size() != 1 || remaining.values.front().name != "Average of Sales") {
        throw std::runtime_error("Removing a pivot measure did not update the report and its filters.");
    }
}

} // namespace

bool CheckFormulon() {
#if defined(__clang__)
    std::cout << "[build] Clang " << __clang_version__;
#elif defined(__GNUC__)
    std::cout << "[build] GCC " << __VERSION__;
#elif defined(_MSC_VER)
    std::cout << "[build] MSVC " << _MSC_VER;
#endif
    std::cout << " C++=" << __cplusplus << " pointer_bits=" << sizeof(void*) * 8
              << " cf_rule_bytes=" << sizeof(fm_cf_rule_t) << " cf_match_bytes=" << sizeof(fm_cf_match_info_t)
              << std::endl;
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
    const struct { const char* name; void (*run)(); } checks[] = {
        {"CheckTables", CheckTables},
        {"CheckCellVisuals", CheckCellVisuals},
        {"CheckChartEditor", CheckChartEditor},
        {"CheckDrawingRoundTrip", CheckDrawingRoundTrip},
        {"CheckPivotRoundTrip", CheckPivotRoundTrip},
        {"CheckTextltPivotProjection", CheckTextltPivotProjection},
        {"CheckWorkbookCalculationAndFormat", CheckWorkbookCalculationAndFormat},
        {"CheckVisibleRowHeight", CheckVisibleRowHeight},
        {"CheckCircularCalculation", CheckCircularCalculation},
    };
    for (const auto& stage : checks) {
        std::cout << "[RUN] " << stage.name << std::endl;
        const auto start = std::chrono::steady_clock::now();
        try {
            stage.run();
        } catch (const std::exception& error) {
            std::cerr << "Formulon check failed: " << stage.name << ": " << error.what() << '\n';
            return false;
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::cout << "[OK] " << stage.name << " elapsed_us="
                  << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() << std::endl;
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
