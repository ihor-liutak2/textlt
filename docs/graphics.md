# TextLT graphics

## Public interfaces

The C++17 target `textlt_graphics` has only standard library dependencies.
Its public headers live in `src/graphics` under `textlt::graphics`.
Link `textlt_graphics_ftxui` to use the FTXUI renderer as well.

| Header | Responsibility |
| --- | --- |
| `model.hpp` | Value types for geometry, transforms, objects, styles, labels and chart series |
| `document.hpp` | Document ownership, ordered layers, identifiers, hit regions and controller |
| `renderer.hpp` | Viewport fitting, rasterization to Canvas and transparent overlay element |
| `sheet/formulon_graphics.hpp` | Worksheet projection and anchor edits in the application target |
| `sheet/chart_editor.hpp` | Draft settings, native chart edits and reversible chart snapshots |
| `sheet/cell_visuals.hpp` | Native sparkline and conditional-format edits, projection and cell rendering |
| `modals/modal_chart.hpp` | Shared Insert Chart and Chart Properties modal |

```cpp
#include "graphics/renderer.hpp"

ftxui::Element Diagram(int columns, int rows) {
    using namespace textlt::graphics;
    Document doc;
    Object badge;
    badge.box = {10, 10, 80, 30};
    badge.content = Shape::Rounded;
    badge.style.fill = 0x185070;
    badge.text.value = "Ready";
    doc.Add(badge);
    Controller input(doc);
    input.Select({50, 25});
    input.Move({0, 2});
    auto view = Viewport::Fit(columns, rows, {0, 0, 100, 50});
    return Overlay(Render(doc, view, input.Selected()));
}
```

Supply positive dimensions after layout. Give the returned element the
same box as the underlying content, with the overlay last in paint order.
Rebuild the viewport when the box changes. Use `view.dots.Inverse` on
the pointer's local dot position to obtain world coordinates. The center
of terminal cell (x, y) is (2x + 1, 4y + 2) dots.

## Coordinates and object ownership

Choose one logical unit throughout a document. X increases rightward and Y
downward. Rotation is clockwise in degrees about the center of the unrotated
box. `Transform::Local` composes a unit rectangle with the parent transform.
`Inverse` requires a nonsingular transform. `Viewport::Fit` centers the
world rectangle, preserving physical proportions given the cell height to
width ratio (default 2). A custom dot transform permits scrolling and zoom.

`Document::Add` takes ownership by value, assigns a nonzero ID when given
zero and rejects duplicate layer IDs and invalid boxes. Layers paint from
index zero to the front. `Reorder`, `Place` and `Remove` address top-level
IDs. Reacquire pointers from `Find` after structural changes. A group owns
its children in local paint order. Set its positive coordinate width and
height independently of the group's outer box. Nesting is limited to 64
levels. Child IDs are local metadata. Select and transform the entire group
as one object. `Controller` borrows its document, selects the frontmost
rotated bounding box and supports relative moves and absolute sizes.
`HitRegion` retains just the ID and transform for delayed pointer input.

| Content | Geometry or data |
| --- | --- |
| Shape | Rectangle, rounded rectangle, ellipse, triangle, diamond or text box |
| Polygon | Closed normalized vertices with even-odd filling |
| Path | Open normalized polyline, terminal arrow or connector with explicit bend points |
| Group | Child objects with a common coordinate frame |
| Chart | Column, horizontal bar, line, area, scatter, pie or doughnut |

Colors are RGB integers. Missing fill or outline means transparent. Stroke
weight is a raster hint in dots. All objects have a plain UTF-8 label,
horizontal and vertical alignment, and four logical margins. Chart series
carry optional colors, names and optional points. Missing points break
lines. Category plots use array position and Y, scatter uses X and Y, and
radial charts use absolute values from the first series. The doughnut hole
is a radius fraction. Series names and categories are available to clients.
To extend the model, add a content alternative, validate its invariants in
the document, and implement its painter and tests. Keep source-specific
interpretation in the host adapter.

## Sheets and DrawingML

Formulon 0.21 owns the package, relationships, drawing parts and chart
references. `SheetGraphics` reads document order and cNvPr IDs, skips
hidden objects and projects the current grid. Formulon's display geometry
maps EMUs (12,700 per point) to visible column widths and row heights.
The final partially visible cell retains its full extent. Outside the
viewport the nearest visible scale is extrapolated. One-cell and absolute
anchors use explicit extents. Two-cell anchors use both markers.
The transient scene uses grid dots as its logical unit. Only hit regions
and the selected ID need to survive the render. No graphics file or workbook
mirror is created.

The adapter reads rect, roundRect, ellipse, triangle, diamond, text boxes,
lines and connectors. It converts rotation from 60,000ths of a degree,
resolves theme colors and maps paragraph alignment and insets. Connector
routes and arrowheads are approximate. The chart adapter asks Formulon to
resolve live source ranges. It supports the seven single-plot 2D families
above. Pictures, Office groups, arbitrary presets and custom geometry,
stacked or combination plots, multiple rings and unresolved sources may
appear as labeled placeholders. An unreadable drawing layer produces a
warning. These are preview limitations. The projection is never serialized.
There are no DOCX or PPTX adapters.

Alt-click selects by bounds. Arrow keys move a drawing one cell.
Shift+arrow changes the far marker or changes a one-cell extent by the
starting cell's size. Escape or a normal click leaves drawing selection.
The terminal must forward Alt with mouse events. Formulon's partial
`update_drawing` patch keeps the original anchor kind, offsets and
unrelated properties. Only shapes, connectors and charts with one-cell or
two-cell anchors are editable. Read-only documents and protected objects
cannot be changed. Shape movements mark the session dirty outside cell undo history.
Chart edits use the spreadsheet history. Existing XLSX save diagnostics
still reject reported losses.

## Creating and editing charts

Select a rectangular range in a writable workbook, then choose **Sheet →
Insert Chart**. The source initially matches the selection. For example,
select A1:C8 with month names in column A, revenue and cost in B and C,
and labels in row 1. Choose Columns, set both header choices to Yes, and
select Line to compare revenue and cost by month.

Use **Sheet → Chart Properties** to edit the only chart on a sheet. With
multiple charts, select one with Alt-click or **Sheet → Select Next Chart**.
Enter opens properties for a selected chart. Click the tabs or focus them
and use Left and Right. Move between fields with Tab, Shift+Tab or the
arrow keys. Click a choice or use Left and Right to cycle its values.
The preview moves below the form in narrow terminals. The wheel over the
preview and the −, Fit and + controls change preview zoom only.

| Tab | Controls |
| --- | --- |
| Data | Type, title, rectangular source, series in rows or columns and header detection |
| Series | Cycle series, set name, category or X reference, value or Y reference and RGB color. Add, remove or restore a series. |
| Style | Legend placement and overlay, horizontal and vertical axis titles, RGB background and doughnut hole percentage (10–90) |
| Size | Top-left cell and width and height in logical pixels at 96 dpi |

Enter ranges as A1 references, such as `B2:B8`. A name or title beginning
with `=` links to a cell. Enter colors as six hex digits, such as `2589DB`.
Choose the data range, orientation, headers and scatter mode before
customizing individual series. Changing these settings can regenerate
series from the range. Scatter uses X/Y pairs. Pie and doughnut previews
require one series. Axis titles apply to charts with axes. A chart defined
by unrelated series may have no rectangular source. Edit its individual
references to keep that layout.

**Apply** commits the draft. **Cancel** or Escape discards it. **Delete**
in Chart Properties or the Delete key on a selected chart removes it.
Ctrl+Z and Ctrl+Y undo and redo changes, including insertion, movement,
resizing and deletion. Save as XLSX to keep charts. CSV has no charts.

### Data flow and preservation

`ChartEditor` keeps settings and per-series edits. Opening a dialog never
inserts a temporary Excel object. For new sources Formulon splits the
range and builds a chart template in memory. Existing charts use the typed
Formulon model. Both paths pass through `ProjectChart`, the same data
resolver and graphics renderer used by the worksheet. Each sheet redraw
resolves references against the live workbook, including edited cells.
The draft preview is regenerated when a field changes.

Apply uses Formulon's chart insertion and typed patch APIs. It leaves
untouched properties in their original parts. Range and chart type changes
can restructure series and axes according to Formulon's conversion rules.
For existing charts a native drawing snapshot captures the original chart,
anchor, position in the drawing list and related parts before patching.
A failed patch restores that snapshot. Undo and Redo exchange the current
drawing with the saved state. An absent drawing represents one side of
an insertion or deletion. Snapshots are held in bounded spreadsheet history
and are never written as application metadata.

Chart sheets, pivot charts, ChartEx, multiple plots, stacked previews and
unsupported chart families are outside the editor's supported scope.
Absolute anchors cannot be repositioned in the editor. The terminal
approximates colors and layout. Excel may display additional formatting.

## Terminal limits and checks

Braille gives 2 by 4 dots per cell. Fills and outlines share one foreground
color per cell. Labels and square selection handles replace dots. Text stays
upright, clips at glyph boundaries and supports explicit line breaks.
The ASCII viewport option substitutes simple marks and question marks for
non-ASCII labels. Very small objects may disappear or merge. Rich text,
effects, gradients, partial opacity, precise font metrics, automatic
routing, full legends, tick labels and full Excel axis formatting are outside
the preview. Canvas allocation depends on visible cells (up to four
million), while chart data depends on visible series size.

Run `ctest --test-dir build -R 'graphics|formulon|spreadsheet_chart'` after building.
The C++ tests cover geometry, selection, layering, group transforms, charts,
clipping and XLSX round trips. On systems with the PTY tests enabled,
the terminal test checks selection, movement, resizing and preservation of
rich text and anchor offsets in the saved XML. The chart test also exercises
live preview, Cancel, native XLSX output, deletion and Undo/Redo across saves.

## Cell visuals

### Sparklines

1. Select one row or column of numbers, such as B2:G2. Choose **Sheet → Insert Sparkline**.
2. Check the destination. TextLT suggests the cell immediately to the right of the selection. You can enter another unmerged cell on the current sheet. A source on another sheet can be written as `Sales!B2:G2` or `'West Coast'!B2:G2`.
3. Choose **Line**, **Column** or **Win/Loss**. The last option displays the sign of each nonzero value. Set the series and negative colors, toggle point markers for a line, or enable the zero axis. Blank axis limits use automatic scaling.
4. Choose **Apply**. To edit or delete the plot, select its destination and open **Sheet → Sparkline Properties**.

The plot occupies the first terminal line of the cell. Its underlying value remains available in the formula field. The sample preview uses fixed numbers so changing settings leaves the workbook untouched. The grid uses the source's current numeric results. In manual calculation mode, press F9 to refresh formulas. CSV imports may contain text. Use **Format Cell → Number** to convert numeric text before plotting.

### Conditional Formatting Rules Manager

Select the target cells and choose **Sheet → Conditional Formatting**. Select **+ New rule** or select an existing rule in the priority list. Use Tab and the arrow keys, or click the controls. The sample uses A1:A6 with values −5, 4, 12, 4, 8 and 20. Enter colors as six hex digits, optionally prefixed with #.

- **Bars** show relative magnitude. **Scale** interpolates from the low color to the high color. **Icons** offers arrows or symbols at 33% and 67% of the numeric range, with optional reversal.
- **Value** supports between, outside, equal, unequal, less than, greater than and inclusive comparisons. Enter two operands for between and outside.
- **Formula** uses the first cell of the range as the reference point. For example, apply `=$B2>100` to A2:D20 to highlight rows where column B exceeds 100.
- **Top/bottom** highlights the specified number of high or low values, including ties. **Duplicates** marks repeated values.

**Apply** saves a new or edited rule. **Up**, **Down** and **Delete** act immediately on the selected rule and close the manager. Lower priority numbers run first. **Stop if true** prevents lower rules from applying to a matching cell where supported. The grid can combine a fill, a bar and an icon. The first matching rule for each effect wins. Escape cancels a draft. Use Undo and Redo for committed changes.

### Terminal and file limits

Save as XLSX to retain these features. CSV only stores cell values. Terminal plots have four vertical dots and sample long series. Imported groups can display multiple sparklines but the properties dialog edits single-item groups only. Date axes, shared group scaling, external or named sources, complex empty-cell policies, custom icon art and gradient bars have limited or no terminal representation. The manager preserves multi-area targets and supports moving or deleting additional imported rule types. The grid displays differential fills and approximates stock icons. Font, border and number-format changes from conditional styles are retained in the workbook.
