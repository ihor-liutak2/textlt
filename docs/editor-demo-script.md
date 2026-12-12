# TextLT 1.2.0 homepage demo script

The [TextLT 1.2.0 homepage recording](media/videos/textlt-1.2.0-demo.mp4) follows this shot list. The [v1.1.2 demo](history.html#archived-editor-demo) is archived on the History page.

The meetup moves to Friday. The organizer updates the announcement, checks the schedule, and marks the task complete. Then a new ticket order comes in. The organizer updates the Excel workbook in TextLT and summarizes ticket revenue by session.

**Format** — 2 minutes at 1470 × 740, silent, with English captions. Allow 70 seconds for the editor and 50 seconds for Excel. Start each action as its caption appears. Trim typing and file browsing where the viewer can already see the result. Hold on the theme change, the two-column editor view, and the pivot totals.

## Setup

- Open `announcement.md` in the `Meetup` project with the `Blueprint` theme. Use the heading `Community meetup` and three lines that mention `Thursday`. Add visible extra spaces before the day in each line. The Markdown extension makes the `Markdown` tab available in Quick Text Formatting.
- Prepare `schedule.txt` with the Friday schedule. Show `7 PM` beside `Workshop` so the organizer can verify the time in the announcement.
- Prepare `checklist.md` with `- [ ] Update the announcement date`. Keep the line short enough to read in the final right-hand pane.
- Save `meetup-tickets.xlsx` in the same project with a worksheet named `Orders`. Use the values below in `A1:C5`, with `C2` empty. Each ticket costs $5. Set workbook calculation to automatic.
- Before recording the Excel sequence, return to `Single` layout in `Options → View Layout...`. Start the new shot with `announcement.md` active, `Pantone Emerald Mint` still applied, and `meetup-tickets.xlsx` visible in the file manager.

| Row | A | B | C |
| --- | --- | --- | --- |
| 1 | Session | Tickets | Revenue |
| 2 | Workshop | 12 | |
| 3 | Talks | 7 | 35 |
| 4 | Workshop | 8 | 40 |
| 5 | Talks | 13 | 65 |

## Editor shot list · 00:00–01:10

| Time | On screen | Caption |
| --- | --- | --- |
| 00:00–00:04 | Start with `announcement.md` open. Show `Community meetup` and all three mentions of `Thursday`. | Plans changed? The meetup is now Friday. |
| 00:04–00:11 | Open Find and Replace with `Ctrl+R`. Fill in `Thursday` and `Friday`, choose `Replace All`, and confirm three matches. Close Find and Replace to show the updated lines. | Update every mention at once |
| 00:11–00:17 | Select the heading with the mouse. Open `Quick Text Formatting` with `Alt+B`, switch to `Word`, and run `Uppercase`. Show `COMMUNITY MEETUP`. | Make the heading stand out |
| 00:17–00:23 | Select the three announcement lines. Open Quick Text Formatting, switch to `Paragraph`, and run `Normalize spaces`. Show the cleaned-up lines. | Clean up pasted text |
| 00:23–00:29 | Select the same lines. Open Quick Text Formatting, switch to `Markdown`, and run `Convert to bullet list`. Show the result and save with `Ctrl+S`. | Turn plain lines into a Markdown list |
| 00:29–00:36 | Open `Options → Theme…` while `Blueprint` is active. Highlight `Pantone Emerald Mint` in `Select Theme` and hold on the live color change. Confirm with `Select`. | Preview a theme before you apply it |
| 00:36–00:42 | Open `Options → Distraction Mode…`. Enter the one-column view, show the announcement with the workspace controls hidden, then click `Exit`. | Hide the controls. Focus on the draft. |
| 00:42–00:49 | Open `schedule.txt` and `checklist.md` from the file manager. Show each filename appearing in the tab strip. Move in closer so all three names and the active-tab highlight are easy to read. | Open files appear as tabs |
| 00:49–00:55 | Click the `schedule.txt` tab to verify the workshop starts at 7 PM. Click `announcement.md` and show the matching time. Keep both the tabs and the document visible as the active tab changes. | Switch files with a click |
| 00:55–01:04 | Open `Options → View Layout…` and show the list of open files. Choose `Two columns`, set `announcement.md` to pane 1 and `checklist.md` to pane 2. Choose `Equal widths` and close the dialog to show the full editor. | Choose what goes in each pane |
| 01:04–01:07 | Change `[ ]` to `[x]` beside `Update the announcement date` and save the checklist. Keep `Friday` visible in the left pane. | Friday confirmed. Checklist done. |
| 01:07–01:10 | Hold on the Friday announcement and the completed checklist. Cut to the single-column layout for the Excel sequence. | The announcement is ready. Now check ticket sales. |

## Excel shot list · 01:10–02:00

| Time | On screen | Caption |
| --- | --- | --- |
| 01:10–01:17 | Open `Options → Theme...`, highlight `GitHub Light`, and hold on the live preview. Confirm with `Select` and use this theme for the rest of the demo. | Switch to GitHub Light |
| 01:17–01:22 | Open `meetup-tickets.xlsx` from the file manager. Show the filename in the file tab strip and the `Orders` worksheet tab below the grid. | Open Excel workbooks in TextLT 1.2.0 |
| 01:22–01:29 | Click `C2`, type `=B2*5`, and press `Enter`. Show the formula before confirming it and hold on the result `60`. | Calculate revenue at $5 per ticket |
| 01:29–01:35 | Click `B2`, replace `12` with `14`, and press `Enter`. Hold on `14` in `B2` and the updated revenue `70` in `C2`. | Two more tickets. Revenue updates as you edit. |
| 01:35–01:47 | Click `A1` and open `Sheet → Pivot Table...`. Show `A1:C5` as the source. Set `Rows` to `Session`, `Values` to `Revenue`, and `Summarize` to `Sum`. Keep `New sheet` as the destination and click `Apply`. Widen columns A and B so the report labels fit. | Summarize ticket revenue by session |
| 01:47–01:57 | Hold on the `Pivot` tab and the totals for `Workshop` (110), `Talks` (100), and both sessions (210). Click `Orders` and then `Pivot` to show both worksheets in the same workbook. Press `Ctrl+S` and let the save finish. | Save both worksheets in one Excel workbook |
| 01:57–02:00 | Hold on the saved workbook and pivot totals. The homepage's `Install TextLT` button carries the call to action. | Try TextLT in your terminal |

The [first editor recording](media/videos/editor-demo.mp4) and its [opening frame](media/videos/editor-demo-poster.webp) remain available.
