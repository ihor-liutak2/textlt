#include "sheet/cell_visuals.hpp"
#include "sheet/formulon_workbook.hpp"
#include "sheet/pivot_calculation.hpp"
#include <c_api/parts/common.h>
#include <io/sparkline_groups.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>

namespace textlt {
namespace {
constexpr auto Set = FM_PATCH_OP_SET;

uint32_t Number(const std::string& text, int base) {
    uint32_t result = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, result, base);
    if (parsed.ec != std::errc{} || parsed.ptr != end ||
        (base == 16 ? text.size() != 6 : result < 1 || result > 1000))
        throw std::invalid_argument(base == 16 ? "Enter six RGB hex digits." : "Rank must be 1–1000.");
    return result;
}

fm_color_t NativeColor(const std::string& text) {
    fm_color_t color{};
    color.kind = FM_COLOR_KIND_RGB;
    color.argb = Number(text, 16) | 0xff000000u;
    return color;
}

uint32_t Resolve(const fm_workbook* book, fm_color_t color, uint32_t fallback) {
    int32_t resolution{};
    uint32_t argb{};
    if (!color.kind || fm_workbook_resolve_color(book, &color, FM_COLOR_CONTEXT_FILL_FOREGROUND,
        &argb, &resolution)) return fallback;
    return argb & 0xffffff;
}

std::string Hex(const fm_workbook* book, fm_color_t color, uint32_t fallback = 0x408ae0) {
    std::ostringstream out;
    out << std::uppercase << std::hex << std::setw(6) << std::setfill('0') << Resolve(book, color, fallback);
    return out.str();
}

fm_color_t Fill(const fm_dxf_t& dxf) {
    return dxf.fill.background.kind ? dxf.fill.background : dxf.fill.foreground;
}

std::string Qualified(const std::string& name, const std::string& range) {
    std::string result = "'";
    for (char c : name) {
        result += c;
        if (c == '\'') result += c;
    }
    return result + "'!" + range;
}

fm_sparkline_group_t Group(const fm_workbook* book, size_t sheet, size_t index) {
    fm_sparkline_group_t group{};
    group.struct_size = sizeof(group);
    RequireFormulon(fm_sheet_get_sparkline_group_at(book, sheet, index, &group), "Read sparkline group");
    return group;
}

fm_cf_rule_t Rule(const fm_workbook* book, size_t sheet, size_t index) {
    fm_cf_rule_t rule{};
    rule.struct_size = sizeof(rule);
    RequireFormulon(fm_sheet_get_cf_rule_at(book, sheet, index, &rule), "Read formatting rule");
    return rule;
}

std::optional<double> AxisLimit(const std::string& input) {
    if (input.empty()) return {};
    auto result = ParseSpreadsheetNumber(input);
    if (!result || !std::isfinite(*result)) throw std::invalid_argument("Use a number or leave the axis limit blank.");
    return result;
}

std::optional<size_t> SourceSheet(const SpreadsheetSession& session, size_t sheet, const std::string& formula) {
    const auto bang = formula.rfind('!');
    if (bang == formula.npos) return sheet;
    const auto name = formula.substr(0, bang);
    for (size_t i = 0; i < session.SheetCount(); ++i) {
        const auto& candidate = session.At(i).name;
        if (candidate == name || Qualified(candidate, "") == name + "!") return i;
    }
    return {};
}

void EditSpark(SpreadsheetSession& session, size_t sheet, const VisualSpec& s) {
    auto book = session.Native().Get();
    const auto source_sheet = SourceSheet(session, sheet, s.range);
    const auto source = ParsePivotRange(s.range.substr(s.range.rfind('!') + 1));
    const auto dest = ParsePivotRange(s.destination);
    if (!source_sheet || !source || (source->First().row != source->Last().row &&
        source->First().column != source->Last().column))
        throw std::invalid_argument("Use one row or column, such as A1:A8 or Sales!C1:F1.");
    if (!dest || !dest->IsSingleCell() || session.At(sheet).MergedRangeAt(dest->First()))
        throw std::invalid_argument("Enter one unmerged destination cell.");
    const auto groups = formulon::io::read_sparkline_groups(book->workbook().sheet(sheet).ext_lst_xml());
    for (size_t i = 0; i < groups.size(); ++i) {
        if (s.index == i) continue;
        for (const auto& item : groups[i].items) {
            const auto existing = ParsePivotRange(item.location);
            if (existing && existing->Contains(dest->First()))
                throw std::invalid_argument("This destination already has a sparkline. Use Sparkline Properties.");
        }
    }
    const auto minimum = AxisLimit(s.minimum), maximum = AxisLimit(s.maximum);
    if (minimum && maximum && *minimum >= *maximum)
        throw std::invalid_argument("The minimum must be less than the maximum.");
    const auto formula = Qualified(session.At(*source_sheet).name, PivotRangeLabel(*source));
    const auto location = PivotAddress(dest->First());
    const fm_sparkline_t item{formula.c_str(), location.c_str()};
    const auto series = NativeColor(s.rgb), negative = NativeColor(s.accent);
    if (s.index) {
        const auto old = Group(book, sheet, *s.index);
        fm_sparkline_group_patch_t p{};
        p.struct_size = sizeof(p);
        p.type_op = p.markers_op = p.display_x_axis_op = Set;
        p.type = s.type;
        p.markers = s.markers;
        p.display_x_axis = s.axis;
        if (Hex(book, old.color_series) != s.rgb) {
            p.color_series_op = Set;
            p.color_series = series;
        }
        if (Hex(book, old.color_negative, 0xe75252) != s.accent) {
            p.color_negative_op = p.negative_op = Set;
            p.negative = 1;
            p.color_negative = negative;
        }
        if (minimum || old.min_axis_type == FM_SPARKLINE_AXIS_TYPE_CUSTOM) {
            p.min_axis_type_op = Set;
            p.min_axis_type = minimum ? FM_SPARKLINE_AXIS_TYPE_CUSTOM : FM_SPARKLINE_AXIS_TYPE_INDIVIDUAL;
            p.manual_min_op = minimum ? Set : FM_PATCH_OP_CLEAR;
            p.manual_min = minimum.value_or(0);
        }
        if (maximum || old.max_axis_type == FM_SPARKLINE_AXIS_TYPE_CUSTOM) {
            p.max_axis_type_op = Set;
            p.max_axis_type = maximum ? FM_SPARKLINE_AXIS_TYPE_CUSTOM : FM_SPARKLINE_AXIS_TYPE_INDIVIDUAL;
            p.manual_max_op = maximum ? Set : FM_PATCH_OP_CLEAR;
            p.manual_max = maximum.value_or(0);
        }
        const auto& original = groups.at(*s.index).items.at(0);
        const auto original_source = ParsePivotRange(original.formula.substr(original.formula.rfind('!') + 1));
        if (original.location != location || SourceSheet(session, sheet, original.formula) != source_sheet ||
            !original_source || PivotRangeLabel(*original_source) != PivotRangeLabel(*source))
            p.items_op = Set;
        p.items = &item;
        p.items_count = 1;
        RequireFormulon(fm_sheet_update_sparkline_group(book, sheet, old.id, &p), "Edit sparkline");
    } else {
        fm_sparkline_group_t g{};
        g.struct_size = sizeof(g);
        g.type = s.type;
        g.markers = s.markers;
        g.display_x_axis = s.axis;
        g.color_series = series;
        g.negative = 1;
        g.color_negative = negative;
        g.color_markers = negative;
        if (minimum) {
            g.min_axis_type = FM_SPARKLINE_AXIS_TYPE_CUSTOM;
            g.has_manual_min = 1;
            g.manual_min = *minimum;
        }
        if (maximum) {
            g.max_axis_type = FM_SPARKLINE_AXIS_TYPE_CUSTOM;
            g.has_manual_max = 1;
            g.manual_max = *maximum;
        }
        g.line_width_pt = 0.75;
        const char* id{};
        RequireFormulon(fm_sheet_add_sparkline_group(book, sheet, &g, &item, 1, &id), "Insert sparkline");
    }
}

void EditRule(fm_workbook* book, size_t sheet, const VisualSpec& s) {
    const auto range = ParsePivotRange(s.range);
    if (!range) throw std::invalid_argument("Enter an A1 range.");
    const fm_cell_rect_t rect{uint32_t(range->First().row), uint32_t(range->First().column),
        uint32_t(range->Last().row), uint32_t(range->Last().column)};
    fm_cf_rule_t r{};
    fm_cf_rule_patch_t p{};
    r.struct_size = sizeof(r);
    p.struct_size = sizeof(p);
    r.type = s.type;
    r.ranges = p.ranges = &rect;
    r.range_count = p.range_count = 1;
    r.stop_if_true = p.stop_if_true = s.stop;
    p.stop_if_true_op = Set;
    if (!s.multiple) p.ranges_op = Set;
    const auto old = s.index ? Rule(book, sheet, *s.index) : fm_cf_rule_t{};
    if (s.index && old.type != s.type) throw std::invalid_argument("Use New for a different rule type.");
    const fm_cfvo_t limits[] = {{FM_CF_VALUE_OBJECT_TYPE_MIN, 0, nullptr}, {FM_CF_VALUE_OBJECT_TYPE_MAX, 0, nullptr}};
    const fm_cfvo_t cutoffs[] = {{FM_CF_VALUE_OBJECT_TYPE_PERCENT, 0, "33"}, {FM_CF_VALUE_OBJECT_TYPE_PERCENT, 0, "67"}};
    const fm_color_t colors[] = {NativeColor(s.accent), NativeColor(s.rgb)};
    std::vector<fm_color_t> scale;
    switch (s.type) {
    case FM_CF_RULE_TYPE_DATA_BAR:
        r.has_data_bar = r.data_bar_show_value = 1;
        r.data_bar_min = limits[0];
        r.data_bar_max = limits[1];
        r.data_bar_max_length_pct = 100;
        r.data_bar_fill = p.data_bar_fill = colors[1];
        if (Hex(book, old.data_bar_fill) != s.rgb) p.data_bar_fill_op = Set;
        break;
    case FM_CF_RULE_TYPE_COLOR_SCALE:
        r.color_scale_count = 2;
        r.color_scale_thresholds = limits;
        r.color_scale_colors = colors;
        if (old.color_scale_count >= 2) {
            scale.assign(old.color_scale_colors, old.color_scale_colors + old.color_scale_count);
            if (Hex(book, scale.front()) != s.accent) scale.front() = colors[0];
            if (Hex(book, scale.back()) != s.rgb) scale.back() = colors[1];
            p.color_scale_colors_op = Set;
            p.color_scale_colors = scale.data();
            p.color_scale_colors_count = old.color_scale_count;
        }
        break;
    case FM_CF_RULE_TYPE_ICON_SET:
        r.has_icon_set = r.icon_set_show_value = r.icon_set_percent = 1;
        r.icon_set = s.icons ? FM_ICON_SET_NAME_THREE_SYMBOLS : FM_ICON_SET_NAME_THREE_ARROWS;
        if (s.index && (old.icon_set == FM_ICON_SET_NAME_THREE_SYMBOLS ||
            old.icon_set == FM_ICON_SET_NAME_THREE_ARROWS) && old.icon_set != r.icon_set) {
            p.icon_set_op = Set;
            p.icon_set = r.icon_set;
        }
        r.icon_set_thresholds = cutoffs;
        r.icon_set_threshold_count = 2;
        r.icon_set_reverse = p.icon_set_reverse = s.reverse;
        p.icon_set_reverse_op = Set;
        break;
    default:
        if (s.type == FM_CF_RULE_TYPE_CELL_IS || s.type == FM_CF_RULE_TYPE_EXPRESSION) {
            if (s.first.empty()) throw std::invalid_argument("Enter a value or formula.");
            r.formula1 = p.formula1 = s.first.c_str();
            p.formula1_op = Set;
            if (s.type == FM_CF_RULE_TYPE_CELL_IS) {
                r.has_op = 1;
                r.op = p.op = s.op;
                p.op_op = Set;
                if (s.op <= 1) {
                    if (s.second.empty()) throw std::invalid_argument("Enter both comparison values.");
                    r.formula2 = p.formula2 = s.second.c_str();
                    p.formula2_op = Set;
                } else if (old.formula2 && *old.formula2) p.formula2_op = FM_PATCH_OP_CLEAR;
            }
        } else if (s.type == FM_CF_RULE_TYPE_TOP10) {
            r.has_rank = 1;
            r.rank = p.rank = Number(s.rank, 10);
            r.bottom = p.bottom = s.bottom;
            p.rank_op = p.bottom_op = Set;
        } else if (s.type != FM_CF_RULE_TYPE_DUPLICATE_VALUES) {
            throw std::invalid_argument("This imported rule can only be moved or deleted.");
        }
        fm_dxf_t dxf{};
        if (old.has_dxf_index)
            RequireFormulon(fm_workbook_get_dxf_at(book, old.dxf_index, &dxf), "Read conditional style");
        if (!s.index || Hex(book, Fill(dxf)) != s.rgb) {
            dxf.has_fill = 1;
            dxf.fill.pattern = FM_FILL_PATTERN_SOLID;
            dxf.fill.foreground = dxf.fill.background = colors[1];
            RequireFormulon(fm_workbook_add_dxf(book, &dxf, &r.dxf_index), "Add conditional style");
            r.has_dxf_index = 1;
            p.dxf_index_op = Set;
            p.dxf_index = r.dxf_index;
        }
    }
    const char* id{};
    RequireFormulon(s.index ? fm_sheet_update_cf_rule_at(book, sheet, *s.index, &p)
        : fm_sheet_add_cf_rule(book, sheet, &r, &id), "Apply formatting rule");
}
} // namespace

std::vector<VisualSpec> ListVisuals(const SpreadsheetSession& session, size_t sheet, bool spark) {
    const auto book = session.Native().Get();
    std::vector<VisualSpec> result;
    if (spark) {
        // The per-item C getters parse the entire extension each time.
        const auto groups = formulon::io::read_sparkline_groups(book->workbook().sheet(sheet).ext_lst_xml());
        for (size_t i = 0; i < groups.size(); ++i) {
            const auto& g = groups[i];
            VisualSpec s;
            s.index = i;
            s.spark = true;
            s.type = static_cast<int>(g.type);
            s.markers = g.markers;
            s.axis = g.display_x_axis;
            if (g.min_axis_type == formulon::io::SparklineAxisType::kCustom && g.has_manual_min)
                s.minimum = FormatSpreadsheetNumber(g.manual_min);
            if (g.max_axis_type == formulon::io::SparklineAxisType::kCustom && g.has_manual_max)
                s.maximum = FormatSpreadsheetNumber(g.manual_max);
            using formulon::c_api::parts::color_spec_to_c;
            s.rgb = Hex(book, color_spec_to_c(g.color_series));
            s.accent = Hex(book, color_spec_to_c(g.color_negative), 0xe75252);
            s.multiple = g.items.size() != 1;
            for (const auto& item : g.items) {
                const auto location = ParsePivotRange(item.location);
                if (!location) continue;
                s.destination = PivotAddress(location->First());
                s.range = item.formula;
                if (SourceSheet(session, sheet, s.range) == sheet) s.range.erase(0, s.range.rfind('!') + 1);
                result.push_back(s);
            }
        }
        return result;
    }
    size_t count{};
    RequireFormulon(fm_sheet_get_cf_rule_count(book, sheet, &count), "Read sheet visuals");
    for (size_t i = 0; i < count; ++i) {
        VisualSpec s;
        s.index = i;
        const auto r = Rule(book, sheet, i);
        s.type = r.type;
        s.priority = r.priority;
        s.stop = r.stop_if_true;
        s.op = r.op;
        s.bottom = r.bottom;
        s.rank = std::to_string(r.rank);
        s.reverse = r.icon_set_reverse;
        s.icons = r.icon_set == FM_ICON_SET_NAME_THREE_SYMBOLS ? 1 :
            r.icon_set == FM_ICON_SET_NAME_THREE_ARROWS ? 0 : 2;
        if (r.formula1) s.first = r.formula1;
        if (r.formula2) s.second = r.formula2;
        s.multiple = r.range_count != 1;
        if (r.range_count) {
            const auto& a = r.ranges[0];
            s.range = PivotRangeLabel({{a.first_row,a.first_col},{a.last_row,a.last_col}});
        }
        if (r.has_data_bar) s.rgb = Hex(book, r.data_bar_fill);
        if (r.color_scale_count) {
            s.accent = Hex(book, r.color_scale_colors[0]);
            s.rgb = Hex(book, r.color_scale_colors[r.color_scale_count - 1]);
        }
        fm_dxf_t dxf{};
        if (r.has_dxf_index && !fm_workbook_get_dxf_at(book, r.dxf_index, &dxf)) s.rgb = Hex(book, Fill(dxf));
        result.push_back(s);
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.priority < b.priority; });
    return result;
}

// Formulon's patches update typed rules and the retained x14 overlay together.
// Swap both for undo, keeping unrelated cells, drawings and the calculation graph live.
struct VisualSnapshot {
    std::vector<formulon::cf::ConditionalFormat> rules;
    std::string extensions;
    std::vector<formulon::RuntimeId> ids;
    explicit VisualSnapshot(formulon::Sheet& sheet) : rules(sheet.conditional_formats()),
        extensions(sheet.ext_lst_xml()), ids(sheet.sparkline_group_ids()) {}
    void Swap(formulon::Sheet& sheet) {
        auto old = sheet.ext_lst_xml();
        rules.swap(sheet.mutable_conditional_formats());
        ids.swap(sheet.sparkline_group_ids());
        sheet.set_ext_lst_xml(std::move(extensions));
        extensions = std::move(old);
    }
};

void ReplayVisual(SpreadsheetSession& session, size_t sheet, VisualChange& change) {
    auto book = session.Native().Get();
    auto& native = book->workbook().sheet(sheet);
    if (change.snapshot) {
        change.snapshot->Swap(native);
    } else {
        const auto& s = change.spec;
        auto snapshot = std::make_shared<VisualSnapshot>(native);
        if (change.action == VisualAction::Remove) {
            RequireFormulon(s.spark ? fm_sheet_remove_sparkline_group(book, sheet, Group(book, sheet, s.index.value()).id)
                : fm_sheet_remove_cf_rule_at(book, sheet, s.index.value()), "Delete visual");
        } else if (change.action != VisualAction::Apply) {
            auto list = ListVisuals(session, sheet, false);
            auto current = std::find_if(list.begin(), list.end(), [&](const auto& a) { return a.index == s.index; });
            if (current == list.end()) throw std::invalid_argument("Choose a rule.");
            if (change.action == VisualAction::Lower) ++current;
            if (current == list.begin() || current == list.end()) throw std::invalid_argument("Already at the edge.");
            RequireFormulon(fm_sheet_set_cf_rule_priority_at(book, sheet, *current->index, (current-1)->priority),
                "Move formatting rule");
        } else if (s.spark) {
            if (s.multiple) throw std::invalid_argument("Grouped sparklines cannot be edited individually.");
            EditSpark(session, sheet, s);
        } else EditRule(book, sheet, s);
        change.snapshot = std::move(snapshot);
    }
    session.InvalidateVisuals();
}

namespace {
// Resolve fills only for the viewport. Conditional formatting takes priority.
// The region numbers are Formulon's ordered table elements through lastTotalCell.
struct TableFills {
    std::array<std::optional<uint32_t>, 13> fill{};
    std::array<size_t, 13> width{};

    void Read(const fm_workbook* book, std::string name) {
        width.fill(1);
        int32_t present = 0;
        fm_table_style_t custom{sizeof(custom)};
        if (fm_workbook_get_table_style(book, name.c_str(), &present, &custom)) return;
        if (present) {
            std::vector<fm_table_style_element_t> elements;
            for (size_t i = 0; i < custom.element_count; ++i) elements.push_back(custom.elements[i]);
            for (const auto& element : elements) {
                const size_t type = element.type;
                if (type >= fill.size()) continue;
                width[type] = std::max<size_t>(element.size, 1);
                fm_dxf_t dxf{};
                if (element.has_dxf_index && !fm_workbook_get_dxf_at(book, element.dxf_index, &dxf) &&
                    dxf.has_fill && Fill(dxf).kind) fill[type] = Resolve(book, Fill(dxf), 0);
            }
            return;
        }
        // Built-ins have no DXFs. Approximate Excel's theme accent families in terminal colors.
        for (std::string_view family : {"TableStyleLight", "TableStyleMedium", "TableStyleDark"}) {
            if (name.compare(0, family.size(), family) != 0) continue;
            unsigned number = 0;
            if (std::from_chars(name.data() + family.size(), name.data() + name.size(), number).ec != std::errc{} ||
                !number) return;
            const auto accent = (number - 1) % 7;
            fm_color_t theme{};
            theme.kind = FM_COLOR_KIND_THEME;
            theme.theme = accent ? 3 + accent : 1;
            const auto shade = [&](double tint) {
                theme.tint = tint;
                return Resolve(book, theme, 0x35669b);
            };
            const bool dark = family == "TableStyleDark";
            fill[1] = shade(dark ? -0.5 : family == "TableStyleLight" ? 0.65 : 0);
            fill[2] = shade(dark ? -0.4 : 0.55);
            fill[3] = fill[4] = shade(dark ? -0.3 : 0.6);
            fill[5] = fill[7] = shade(dark ? -0.15 : 0.82);
            if (dark) fill[0] = shade(-0.35);
            return;
        }
    }

    size_t Stripe(size_t first, size_t position) const {
        return first + (position % (width[first] + width[first + 1]) >= width[first]);
    }
};

void EvaluateTables(const SpreadsheetSession& session, size_t sheet, CellRange visible, VisualMap& out) {
    const auto* book = session.Native().Get();
    size_t count = 0;
    if (fm_sheet_get_table_count(book, sheet, &count)) return;
    for (size_t i = 0; i < count; ++i) {
        fm_table_info_t table{sizeof(table)};
        if (fm_sheet_get_table_at(book, sheet, i, &table) || !table.style_name) continue;
        const auto r = table.range;
        const auto area = visible.Intersection({{r.first_row, r.first_col}, {r.last_row, r.last_col}});
        if (!area) continue;
        TableFills style;
        style.Read(book, table.style_name);
        const auto& hidden = session.At(sheet).hidden_rows;
        const auto first_data = r.first_row + table.header_row_count;
        const auto start = std::max<size_t>(area->First().row, first_data);
        size_t stripe = start - first_data - std::distance(hidden.lower_bound(first_data), hidden.lower_bound(start));
        for (size_t row = area->First().row; row <= area->Last().row; ++row) {
            if (hidden.count(row)) continue;
            const bool header = table.header_row_count && row == r.first_row;
            const bool total = table.totals_row_count && row == r.last_row;
            for (size_t col = area->First().column; col <= area->Last().column; ++col) {
                auto fill = style.fill[0];
                const auto layer = [&](size_t type) { if (style.fill[type]) fill = style.fill[type]; };
                if (table.show_column_stripes) layer(style.Stripe(7, col - r.first_col));
                if (table.show_row_stripes && !header && !total) layer(style.Stripe(5, stripe));
                if (table.show_first_column && col == r.first_col) layer(3);
                if (table.show_last_column && col == r.last_col) layer(4);
                if (header || total) {
                    layer(header ? 1 : 2);
                    if (col == r.first_col) layer(header ? 9 : 11);
                    if (col == r.last_col) layer(header ? 10 : 12);
                }
                if (fill && !out[{row, col}].fill) out[{row, col}].fill = fill;
            }
            if (!header) ++stripe;
        }
    }
}

// GCC 11 Release miscompiled the conditional array selection with a
// std::min<int> subscript. Select the glyph using the native bucket directly.
const char* IconGlyph(int32_t set, uint8_t index) {
    if (set == FM_ICON_SET_NAME_NO_ICONS) return "";
    if (set >= FM_ICON_SET_NAME_FOUR_ARROWS) {
        static constexpr const char* levels[] = {"▁ ", "▃ ", "▄ ", "▆ ", "█ "};
        return levels[index < 4 ? index : 4];
    }
    const bool symbols = set == FM_ICON_SET_NAME_THREE_SYMBOLS;
    switch (index) {
    case 0: return symbols ? "✗ " : "↓ ";
    case 1: return symbols ? "! " : "→ ";
    default: return symbols ? "✓ " : "↑ ";
    }
}

void EvaluateRules(const fm_workbook* book, size_t sheet, CellRange visible, VisualMap& out) {
    if (book->workbook().sheet(sheet).conditional_formats().empty()) return;
    fm_cell_rect_t rect{uint32_t(visible.First().row), uint32_t(visible.First().column),
        uint32_t(visible.Last().row), uint32_t(visible.Last().column)};
    fm_cf_results_t* raw{};
    if (fm_sheet_evaluate_cf_range(book, sheet, &rect, nullptr, &raw)) return;
    std::unique_ptr<fm_cf_results_t, decltype(&fm_cf_results_destroy)> results(raw, fm_cf_results_destroy);
    size_t cells{};
    fm_cf_results_get_cell_count(raw, &cells);
    for (size_t i = 0; i < cells; ++i) {
        uint32_t row{}, col{};
        size_t matches{};
        if (fm_cf_results_get_cell_at(raw, i, &row, &col, &matches)) continue;
        auto& v = out[{row, col}];
        bool bar = false;
        for (size_t j = 0; j < matches; ++j) {
            fm_cf_match_info_t m{};
            m.struct_size = sizeof(m);
            if (fm_cf_results_get_match_at(raw, i, j, &m)) continue;
            if (m.kind == FM_CF_MATCH_KIND_COLOR_SCALE && !v.fill) v.fill = m.color.argb & 0xffffff;
            if (m.kind == FM_CF_MATCH_KIND_DIFFERENTIAL_FORMAT && !v.fill && m.has_dxf_index) {
                fm_dxf_t dxf{};
                if (!fm_workbook_get_dxf_at(book, m.dxf_index, &dxf) && dxf.has_fill && Fill(dxf).kind)
                    v.fill = Resolve(book, Fill(dxf), 0);
            }
            if (m.kind == FM_CF_MATCH_KIND_DATA_BAR && !bar) {
                bar = true;
                v.axis = m.bar_axis_position_pct / 100.;
                v.bar = m.bar_length_pct / (m.bar_is_negative ? -100. : 100.);
                if (m.bar_direction == FM_CF_DATA_BAR_DIRECTION_RIGHT_TO_LEFT) {
                    v.axis = 1 - v.axis;
                    v.bar = -v.bar;
                }
                v.bar_color = m.bar_fill.argb & 0xffffff;
            }
            if (m.kind == FM_CF_MATCH_KIND_ICON_SET && v.icon.empty()) {
                v.icon = IconGlyph(m.icon_set, m.icon_index);
            }
        }
    }
}

void EvaluateSparks(const SpreadsheetSession& session, size_t sheet, CellRange visible, VisualMap& out) {
    const auto book = session.Native().Get();
    const auto& xml = book->workbook().sheet(sheet).ext_lst_xml();
    if (xml.empty()) return;
    using namespace formulon::io;
    for (const auto& group : read_sparkline_groups(xml)) {
        const auto color = [&](const auto& c, uint32_t fallback) {
            return Resolve(book, formulon::c_api::parts::color_spec_to_c(c), fallback);
        };
        for (const auto& item : group.items) {
            const auto dest = ParsePivotRange(item.location);
            if (!dest || !visible.Contains(dest->First())) continue;
            const auto bang = item.formula.rfind('!');
            const auto source = ParsePivotRange(item.formula.substr(bang + 1));
            if (!source || (source->First().row != source->Last().row &&
                source->First().column != source->Last().column)) continue;
            const auto index = SourceSheet(session, sheet, item.formula);
            if (!index) continue;
            SparkPlot plot;
            plot.type = static_cast<int>(group.type);
            plot.axis = group.display_x_axis;
            plot.markers = group.markers;
            plot.series = color(group.color_series, plot.series);
            plot.negative = group.negative ? color(group.color_negative, plot.negative) : plot.series;
            plot.marker = color(group.color_markers, plot.marker);
            plot.baseline = color(group.color_axis, plot.baseline);
            if (group.min_axis_type == SparklineAxisType::kCustom && group.has_manual_min) plot.minimum = group.manual_min;
            if (group.max_axis_type == SparklineAxisType::kCustom && group.has_manual_max) plot.maximum = group.manual_max;
            const auto& cells = session.At(*index).Cells();
            const auto& native = book->workbook().sheet(*index);
            const bool horizontal = source->First().row == source->Last().row;
            const auto empty = group.empty_cells_as == SparklineEmptyCells::kZero ? 0. :
                std::numeric_limits<double>::quiet_NaN();
            // Bound the cache by terminal resolution even for whole-column sources.
            // Keep the strongest excursion of each bucket.
            const size_t count = std::min<uint64_t>(source->Area(), 2 * Sheet::kMaxColumnWidth);
            plot.values.resize(count, empty);
            for (auto it = cells.lower_bound(source->First()); it != cells.end() && !(source->Last() < it->first); ++it) {
                if (!source->Contains(it->first) || it->second.kind != Cell::Kind::Number) continue;
                const auto pos = horizontal ? it->first.column - source->First().column : it->first.row - source->First().row;
                const auto value = native.resolve_cell_value(uint32_t(it->first.row), uint32_t(it->first.column));
                if (!value.is_number()) continue;
                auto& bucket = plot.values[pos * count / source->Area()];
                if (!std::isfinite(bucket) || std::abs(bucket) <= std::abs(value.as_number()))
                    bucket = value.as_number();
            }
            if (group.right_to_left) std::reverse(plot.values.begin(), plot.values.end());
            out[dest->First()].plot = std::move(plot);
        }
    }
}
} // namespace

VisualMap EvaluateVisuals(const SpreadsheetSession& session, size_t sheet, CellRange visible) {
    VisualMap out;
    if (session.LoadedWorkbook()) {
        EvaluateRules(session.Native().Get(), sheet, visible, out);
        EvaluateTables(session, sheet, visible, out);
        EvaluateSparks(session, sheet, visible, out);
    }
    return out;
}

ftxui::Color VisualColor(uint32_t rgb) {
    return (ftxui::Color::RGB)((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

ftxui::Element DrawSpark(const SparkPlot& plot, int width) {
    if (width <= 0 || plot.values.empty()) return ftxui::text("");
    const int dots = width * 2;
    ftxui::Canvas canvas(dots, 4);
    double low = plot.type || plot.axis ? 0 : std::numeric_limits<double>::infinity(), high = -low;
    for (auto v : plot.values) if (std::isfinite(v)) {
        low = std::min(low, v);
        high = std::max(high, v);
    }
    low = plot.minimum.value_or(low);
    high = plot.maximum.value_or(high);
    const auto y = [&](double v) {
        if (plot.type == 2) return v > 0 ? 0 : v < 0 ? 3 : 2;
        if (high <= low) return 2;
        const auto ratio = (high/2 - v/2) / (high/2 - low/2);
        return std::isfinite(ratio) ? int(std::round(3 * std::clamp(ratio, 0., 1.))) : 2;
    };
    const int zero = y(0);
    if (plot.axis) canvas.DrawPointLine(0, zero, dots-1, zero, VisualColor(plot.baseline));
    int previous = -1, last_y = 0;
    const auto n = plot.values.size();
    for (size_t i = 0; i < n; ++i) {
        double v = plot.values[i];
        if (!std::isfinite(v)) { previous = -1; continue; }
        const int x = n == 1 ? dots/2 : int(i * (dots-1) / (n-1));
        const int height = y(v);
        auto color = VisualColor(v < 0 ? plot.negative : plot.series);
        if (plot.type) {
            if (v == 0) continue;
            const int left = int(i * dots / n);
            const int right = std::max(left, int((i+1) * dots / n) - 2);
            const int base = plot.type == 2 ? (v > 0 ? 1 : 2) : v > 0 ? std::max(0, zero-1) : std::min(3, zero+1);
            for (int col = left; col <= right; ++col)
                canvas.DrawPointLine(col, base, col, height, color);
        } else {
            if (previous >= 0) canvas.DrawPointLine(previous, last_y, x, height, color);
            canvas.DrawPoint(x, height, true, color);
            previous = x;
            last_y = height;
        }
    }
    if (plot.markers && !plot.type) for (size_t i = 0; i < n; ++i) {
        if (!std::isfinite(plot.values[i])) continue;
        const int x = n == 1 ? dots/2 : int(i * (dots-1) / (n-1));
        const int height = y(plot.values[i]);
        canvas.DrawPoint(x, height < 2 ? height+1 : height-1, true, VisualColor(plot.marker));
    }
    return graphics::Overlay(std::move(canvas)) | ftxui::size(ftxui::WIDTH, ftxui::EQUAL, width) |
        ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, 1);
}
} // namespace textlt
