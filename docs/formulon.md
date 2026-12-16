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
