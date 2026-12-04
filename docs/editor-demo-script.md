# TextLT homepage editor demo script

The [70-second recording](media/videos/editor-demo-70s.mp4) follows this shot list.

The meetup moves to Friday. The organizer updates the announcement, cleans up the copy, checks the schedule, and marks the task complete. The whole job happens in one terminal with familiar file tabs, menus, and mouse controls.

**Format** — 70 seconds, silent, with English captions. Start each action as its caption appears. Trim typing and file browsing where the viewer can already see the result. Hold on the theme change, the active file tab, and the final two-column view.

## Setup

- Open `announcement.md` in the `Meetup` project with the `Blueprint` theme. Use the heading `Community meetup` and three lines that mention `Thursday`. Add visible extra spaces before the day in each line. The Markdown extension makes the `Markdown` tab available in Quick Text Formatting.
- Prepare `schedule.txt` with the Friday schedule. Show `7 PM` beside `Workshop` so the organizer can verify the time in the announcement.
- Prepare `checklist.md` with `- [ ] Update the announcement date`. Keep the line short enough to read in the final right-hand pane.

## Shot list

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
| 01:07–01:10 | Hold on both files and show the closing caption. The homepage's `Install TextLT` button carries the call to action. | Try TextLT in your terminal |

References for the original demo are the [homepage description](index.html#editor-demo-description), its [opening frame](media/videos/editor-demo-poster.webp), and the [original recording](media/videos/editor-demo.mp4).
