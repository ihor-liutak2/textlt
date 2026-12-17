# Formulon integration

TextLT pins [v0.21.0](https://github.com/libraz/formulon/tree/5b8a25d13c67f374ec68cc34e1323d445355b5a2).
See the [0.20 guide](https://github.com/libraz/formulon/blob/v0.20.0/docs/releases/upgrading-0.20.md)
and [0.21 guide](https://github.com/libraz/formulon/blob/v0.21.0/docs/releases/upgrading-0.21.md).

## Building and shipping

Reconfigure and rebuild all C API consumers together. The format defaults
and three shape structs grew. Initialize each size from the compiled type.
The parser transforms and pivot projection also include private C++ headers,
so check those against the pinned source at each upgrade.

TextLT links `formulon_static`. Release jobs run CTest before packaging on
Linux, Windows/MSVC and macOS ARM64. The Docker build includes `patches/`.
No Formulon shared library or additional runtime files are needed. Keep the
pugixml patch because upstream still forces compact and exception settings
after TextLT creates its own v1.16 target. The two XLSB patches, GCC 11
pivot workaround and MSVC source adjustments still target the same code.

## Calculation and layout

- A synchronization starts a manual batch at the first write and restores
  the exact previous mode. Restoring an automatic mode can solve cycles, so
  skip the switch for read-only synchronization. A calculation error with
  `edit=applied` means the mutation succeeded. Do not replay it.
- Manual F9 requests one explicit pass even on a clean workbook. Save uses
  Formulon's dirty-cell policy and honors `calcOnSave`. Count cycles with
  the sheet API. A dependent can hold its previous result without being a
  cycle member.
- Use the visible default height for terminal rows, including sheets hidden
  by default. Missing defaults depend on the profile's Normal font. Mac
  profiles can override a stored non-custom height on screen. Preserve
  imported defaults and custom flags. Writing a new default sets
  `customHeight` and can change print pagination. Keep the original native
  workbook for export so existing drawings retain their anchors and styles.
  TextLT creates no shapes and relies on no generated shape names.

Run `ctest --test-dir build -C Release --output-on-failure`. The native
`textlt_formulon_check` covers calculation and pivot behavior on all platforms.
The Unix spreadsheet PTY tests also inspect saved OOXML and exercise editing.

## Structured tables and AutoFilter

The native workbook owns table definitions, calculated columns, styles,
filter criteria and row visibility. The grid projects header buttons and
hidden row layouts. Unsupported filter XML is left in the workbook. Hidden
buttons and tables without a visible header do not offer a dropdown.
The filter editor uses the typed worksheet and table APIs. Collect display
strings before requesting the filter because the handle owns its scratch
arrays. Replace only the chosen column and reapply the filter. Formulon
recomputes visibility across the filter body, including manually hidden
rows. For newly created tables with totals, check the filter end row
because Formulon 0.21 can initially use the entire insertion rectangle.

Use the existing stable sort order. Bind formula-bar references such as
`[@Actual]` to the owning table before shifting relative A1 references.
Undo swaps a compressed workbook snapshot to restore native metadata and
cross-sheet formula changes together. A later edit outside spreadsheet
history invalidates that snapshot. Snapshot size scales with workbook size.
The terminal previews theme-based built-in fills and custom differential
fills. Conditional formatting overrides table fills. Excel retains the
original style definition, including formatting the terminal cannot show.

The native check builds an OperatingExpenses table at B4:F25. The Unix
terminal test covers insertion and sorting. To exercise the original
workbook, run the following from the repository root. The test edits a
temporary copy and inspects the resulting OOXML.

```sh
python3 -B tests/spreadsheet_table_pty_test.py build/textlt "/path/to/Monthly company budget1.xlsx"
```

## Future Host Functions

These are proposals. No callbacks are registered by TextLT.

| Candidate | Mode | Existing implementation to reuse |
| --- | --- | --- |
| JSON Tools | SYNC | Map bounded JSON inputs to `RunJsonQuery` and return scalar values or rectangular arrays. |
| Text Processors | SYNC | Allowlist deterministic, fast `ApplyBuiltinTextProcessor` operations with explicit parameters. |
| Lua | ASYNC | Run an approved local processor by ID through `TextParserLuaEngine::RunScript` with strict `LuaParserLimits`. Reject workbook-supplied code. |
| Translation | ASYNC | Extract the Quick AI translation prompt builder and send text and target language to `AiBackend::Run` on a worker. |
| AI | ASYNC or STREAM | Return one response or throttle cumulative snapshots from the backend progress callback. |

Start with local synchronous functions. Register per workbook with
`fm_workbook_add_host_function` before the first value read. Use a TextLT
namespace, validate argument types and sizes, and keep worker invocation
disabled until thread safety is verified. Return via
`fm_host_call_set_result_value` or `fm_host_call_set_result_array`.
Registration transfers user data on an applied edit even if calculation fails.

For background work, require explicit trust and provider consent before
sending any workbook data. Keep credentials outside formulas. Limit
concurrency, time and cost. Copy inputs before returning from the callback,
create a token with `fm_host_call_create_token`, and account for identical
calls sharing a token. Post one final result for ASYNC or partial snapshots
and a final result for STREAM via `fm_workbook_post_host_result_value`.
Only the latest partial between calculations is published. Use
`fm_workbook_post_host_failure` for failures. Implement `on_cancel`, stop
in-flight posts before returning from cancellation, and drain workers
before destroying the workbook.

The result listener runs on the posting thread. Queue a refresh on the
workbook owner thread. Never edit or recalculate inside a callback.
Use automatic value reads for publication and respect manual calculation.
Pending calls show `#BUSY!` and save as `#VALUE!`. Define a save policy
before enabling these functions. `fm_workbook_has_pending_host_calls`
tracks first delivery only, so track unfinished streams separately.

## Cell visuals in 0.21

`src/sheet/cell_visuals.cpp` uses the pinned C API for authoring. Excel
sparkline groups live in worksheet x14 extensions. The third native kind
is Stacked (Win/Loss). The C item getter prefixes formulas with `=`.
For viewport reads and enumeration, use `io::read_sparkline_groups`
once per sheet extension and consume the unprefixed references. Read
numeric results from the native sheet cache. The renderer uses the
graphics library's transparent Canvas overlay.

For conditional formatting, use the enumeration index for updates and
the priority for display order. The priority setter inserts at a priority
and shifts following rules, including retained x14 entries. Moving down
therefore promotes the next rule. Use field patches to retain unsupported
settings. Differential formats are workbook resources shared by rules.
Changing a color creates a style from the existing differential format
so other references keep their style. Unused styles can remain after undo.

The grid requests one sparse `fm_sheet_evaluate_cf_range` result for
the visible rectangle. Formulon limits a single request to 1,048,576
cells. The evaluator handles formula offsets, aggregates over rule ranges,
priority and Stop If True. The native writer can omit Stop If True on
extension-only bars and stock icons. The pane caches the projection by
workbook, sheet, viewport and content revision. Neither scrolling nor
painting calls workbook recalculation.

Undo swaps the sheet's native conditional-format blocks, extension XML
and runtime sparkline IDs together. These private Formulon C++ types
need review on upgrades. Run `textlt --formulon-check` for native edits,
rendering and XLSX round trips, and `ctest -R spreadsheet_visuals` for
the mouse and keyboard workflow.
