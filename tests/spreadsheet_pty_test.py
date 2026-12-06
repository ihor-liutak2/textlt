import csv
import os
from pathlib import Path
import sys
import tempfile

from editor_context_menu_pty_test import ESC, Terminal


def choose_file(term, action, dialog_title, filename):
    term.click("File")
    term.click_at(term.wait_for(action))
    term.wait_for(dialog_title)
    for row_number, row in enumerate(term.rows, 1):
        if "FILE" in row.split() and filename in row:
            term.click_at((row.index(filename) + 1, row_number))
            term.send("\r")
            return
    raise AssertionError(f"Missing file in picker: {filename}\n" + "\n".join(term.rows))


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-") as directory:
        root = Path(directory)
        text = root / "notes.txt"
        text.write_text("plain document", encoding="utf-8")
        table = root / "data.CSV"
        table.write_bytes(
            b'\xef\xbb\xbfName,Code,Comment,\r\n"Bob, Jr.",=A1,"first\r\nline ""two""",\r\n'
            b'Alice,00123,last,'
        )
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, [text, table], env) as term:
            source = table.read_bytes()
            term.wait_for("data.CSV | Plain Text")
            term.position("Name,Code,Comment,")
            assert all("Sheet 1" not in row for row in term.rows), term.rows
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", table.name)
            term.wait_for("Sheet 1")
            assert table.read_bytes() == source
            term.position("[<] [>]")
            term.position("[+]")
            term.position("notes.txt")
            term.position("CSV")

            x, y = term.position("=A1")
            term.click_at((x, y))
            term.position("B2")
            term.send("draft")
            term.send(ESC)
            term.position("=A1")

            term.send("00124\r")
            assert any("* data.CSV" in row for row in term.rows), term.rows
            term.send("\x13")
            saved = table.read_bytes()
            assert saved.startswith(b"\xef\xbb\xbf")
            assert b'first\r\nline ""two""' in saved
            assert saved.endswith(b"Alice,00123,last,")
            with table.open(encoding="utf-8-sig", newline="") as stream:
                assert list(csv.reader(stream)) == [
                    ["Name", "Code", "Comment", ""],
                    ["Bob, Jr.", "00124", 'first\r\nline "two"', ""],
                    ["Alice", "00123", "last", ""],
                ]

            choose_file(term, " Open... ", "Open File", table.name)
            term.wait_for("data.CSV | Plain Text")
            term.position("Name,Code,Comment,")
            assert all("Sheet 1" not in row for row in term.rows), term.rows
            assert table.read_bytes() == saved
            choose_file(term, " Import... ", " Import ", table.name)
            term.wait_for("Sheet 1")

            _, row = term.position("Bob, Jr.")
            assert "│" in term.rows[row - 1][:-1] and "┼" in term.rows[row], term.rows
            assert "┊" not in term.rows[row - 1] and "┄" not in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" in term.rows[row - 1] and "┄" in term.rows[row]
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" not in term.rows[row - 1] and "┄" in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            term.click_at(term.wait_for("Show horizontal gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" in term.rows[row - 1] and "┄" not in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "│" in term.rows[row - 1][:-1] and "┊" not in term.rows[row - 1], term.rows
            assert "┼" not in term.rows[row], term.rows

            term.click("notes.txt")
            term.wait_for("plain document")
            term.send("x")
            term.send("\x13")
            text_contents = text.read_text(encoding="utf-8")
            assert text_contents == "xplain document", (text_contents, term.rows)
            term.click("data.CSV")
            term.wait_for("Sheet 1")
            term.position("00124")
            assert table.read_bytes() == saved

            term.click("Alice")
            term.send("draft")
            choose_file(term, " Open... ", "Open File", table.name)
            term.wait_for("Save or close the open document")
            term.send(ESC)
            term.wait_for("data.CSV * | CSV")
            x, y = term.position("data.CSV")
            close_x = term.rows[y - 1].index("┊×", x - 1) + 2
            term.click_at((close_x, y))
            term.wait_for("Save changes to data.CSV before closing?")
            term.click("Don't Save")
            term.wait_for("xplain document")
            assert table.read_bytes() == saved

            term.click("File")
            term.wait_for(" New Text ")
            term.click(" New Sheet ")
            term.wait_for("● 1: Untitled Sheet | CSV")
            term.position("Sheet 1")
            term.send("00123")
            term.send("\x13")
            term.click_at(term.wait_for("Untitled.csv"))
            term.send("\r")
            term.wait_for("● 1: Untitled.csv | CSV")
            assert (root / "Untitled.csv").read_bytes() == b"00123"
            assert text.read_text(encoding="utf-8") == "xplain document"

        wide = root / "wide.csv"
        with wide.open("w", encoding="utf-8", newline="") as stream:
            writer = csv.writer(stream)
            for row in range(60):
                writer.writerow([f"r{row + 1}c{column + 1}" for column in range(15)])
        with Terminal(binary, root, wide, env) as term:
            term.wait_for("wide.csv | Plain Text")
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", wide.name)
            _, tabs_y = term.wait_for("Sheet 1")
            horizontal_y = tabs_y - 1
            vertical_thumb = term.position("┃")
            term.drag(vertical_thumb, (vertical_thumb[0], tabs_y))
            term.wait_for("r60c1")
            horizontal_bar = term.rows[horizontal_y - 1]
            thumb_x = horizontal_bar.index("━") + 1
            track_end = horizontal_bar.rindex("─") + 1
            term.drag((thumb_x, horizontal_y), (track_end, horizontal_y))
            term.wait_for("r60c15")
            term.position("A1")
            term.click_at((thumb_x, horizontal_y))
            assert all("r60c15" not in row for row in term.rows), term.rows
            term.position("A1")
            term.send(f"{ESC}[C" * 10 + f"{ESC}[B" * 40)
            term.wait_for("K41")
            term.position("r41c11")
            original = wide.read_bytes()
            term.click("[+]")
            term.wait_for("Sheet 2")
            term.position("A1")
            term.send("extra\r")
            term.send(f"{ESC}[C" * 11 + f"{ESC}[B" * 5)
            term.wait_for("L7")
            column_x, header_y = term.position(" H ")
            term.click_at((column_x, header_y))
            term.wait_for("H7")
            term.click_at((column_x, header_y + 2 * 8))
            term.wait_for("H8")
            term.send("far\r")
            term.send(f"{ESC}[B" * 20)
            term.wait_for("H29")
            term.click("Sheet 1")
            term.wait_for("K41")
            term.position("r41c11")
            term.click("Sheet 2")
            term.wait_for("H29")
            term.send("\x13")
            term.wait_for("Save Sheet as CSV")
            term.click("wide - Sheet 2.csv")
            term.send("\r")
            term.wait_for("Sheet 2")
            with (root / "wide - Sheet 2.csv").open(newline="", encoding="utf-8") as stream:
                exported = list(csv.reader(stream))
            assert len(exported) == 8
            assert exported[0] == ["extra"]
            assert exported[-1] == [""] * 7 + ["far"]
            assert wide.read_bytes() == original

            for index in range(3, 10):
                term.click("[+]")
                term.wait_for(f"Sheet {index}")
            assert all("Sheet 1 " not in row for row in term.rows), term.rows
            for _ in range(8):
                term.click("[<]")
            term.wait_for("Sheet 1")
            term.click("[>]")
            term.wait_for("Sheet 2")
            assert all("Sheet 1 " not in row for row in term.rows), term.rows


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
