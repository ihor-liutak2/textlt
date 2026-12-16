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
cannot be changed. Changes mark the session dirty outside cell undo history.
Existing XLSX save diagnostics still reject reported losses. TextLT offers
no drawing insertion or chart-source editing UI.

## Terminal limits and checks

Braille gives 2 by 4 dots per cell. Fills and outlines share one foreground
color per cell. Labels and square selection handles replace dots. Text stays
upright, clips at glyph boundaries and supports explicit line breaks.
The ASCII viewport option substitutes simple marks and question marks for
non-ASCII labels. Very small objects may disappear or merge. Rich text,
effects, gradients, partial opacity, precise font metrics, automatic
routing, legends, tick labels and full Excel axis formatting are outside
the preview. Canvas allocation depends on visible cells (up to four
million), while chart data depends on visible series size.

Run `ctest --test-dir build -R 'graphics|formulon'` after building.
The C++ tests cover geometry, selection, layering, group transforms, charts,
clipping and XLSX round trips. On systems with the PTY tests enabled,
the terminal test checks selection, movement, resizing and preservation of
rich text and anchor offsets in the saved XML.
