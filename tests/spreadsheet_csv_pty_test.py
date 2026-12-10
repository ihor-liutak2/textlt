import csv
import os
from pathlib import Path
import sys
import tempfile

from spreadsheet_pty_test import ESC, Terminal, choose_cell_action, choose_file, terminal_clipboard_reply, write_excel_style_fixture
from spreadsheet_recalculation_pty_test import F9, select_cell, select_sheet, write_manual_workbook


def read_csv(path):
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.reader(stream))


def open_export(term):
    term.click(" Sheet ")
    term.click(" Export Sheet as CSV... ")
    term.wait_for("Export Sheet as CSV")


def run_cell_history(binary, root, environment):
    path = root / "history.csv"
    path.write_text("seed,spare\n", encoding="utf-8")
    dirty = "history.csv * | CSV"
    clean = "history.csv | CSV"
    with Terminal(binary, root, path, dict(environment, TEXTLT_TERMINAL_CLIPBOARD="1")) as term:
        choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", path.name)
        column, _ = term.position(" A ")
        _, row = term.position(" 1 ")
        target = column, row
        term.click_at(target)
        term.send("typed\r")
        term.position(dirty)
        term.position("Sheet 1*┊")
        term.send("\x1a")
        term.position(clean)
        term.position("Sheet 1┊")
        term.position("seed")
        term.send("\x19")
        term.position(dirty)
        term.position("typed")
        term.send("\x13")
        term.position(clean)
        assert read_csv(path)[0][0] == "typed"

        term.click_at(target)
        term.send(ESC + "[3~")
        term.position(dirty)
        assert all("typed" not in row for row in term.rows)
        term.send("\x1a")
        term.position(clean)
        term.position("typed")
        term.send("\x19")
        term.position(dirty)

        assert b"52;c;?" in choose_cell_action(term, target, "Paste")
        terminal_clipboard_reply(term, "pasted")
        term.position("pasted")
        term.send("\x1a")
        term.position(dirty)
        assert all("pasted" not in row for row in term.rows)
        term.send("\x1a")
        term.position(clean)
        term.position("typed")
        term.send("\x19")
        term.send("\x19")
        term.position("pasted")

        backup = path.with_suffix(".bak")
        path.rename(backup)
        path.mkdir()
        term.send("\x13")
        term.position("Destination is not a regular file.")
        term.position(dirty)
        path.rmdir()
        backup.rename(path)
        term.send("\x1a")
        term.position(dirty)
        term.send("\x1a")
        term.position(clean)
        assert read_csv(path)[0][0] == "typed"

        term.click_at(target)
        term.send("\x1a")
        term.position("seed")
        term.position(dirty)
        term.send("branch\r")
        term.send("\x1a")
        term.position("seed")
        term.position(dirty)
        term.click_at(target)
        term.send("typed\r")
        term.send("\x13")
        term.position(clean)

        term.click_at(target)
        choose_cell_action(term, target, "Enable Word Wrap")
        term.send("another edit\r")
        term.send("\x1a")
        term.position("typed")
        term.position(dirty)
        term.position("Sheet 1*┊")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-csv-") as directory:
        root = Path(directory)
        home = root / "home"
        environment = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                           XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                           XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        source = root / "source.csv"
        source.write_bytes(b'Code,Literal,Comment,Amount\n00123,=A1,"Line 1,\nline ""2""",3\n')
        with Terminal(binary, root, source, environment) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", source.name)
            term.wait_for("source.csv | CSV")
            code = term.position("00123")
            term.click_at(code)
            term.send("00124\r")
            term.send("\x13")
            term.position("source.csv | CSV")
            assert read_csv(source) == [
                ["Code", "Literal", "Comment", "Amount"],
                ["00124", "=A1", 'Line 1,\nline "2"', "3"],
            ]

            term.click_at(term.position("00124"))
            term.send("00125\r")
            term.click("File")
            term.click(" Save All ")
            term.position("source.csv | CSV")
            assert read_csv(source)[1][0] == "00125"

            invalid = root / "invalid.csv"
            cases = [
                (b'\xef\xbb\xbfhead\r\n"first\r\nsecond",\xff',
                 "line 3, record 2, field 2: invalid UTF-8"),
                (b'head\n"first\rsecond"x',
                 "line 3, record 2, field 1: unexpected character after closing quote"),
                (b'head\r\nvalue,bad"quote',
                 "line 2, record 2, field 2: unexpected quote in unquoted field"),
                (b'head\n"first\nsecond',
                 "line 3, record 2, field 1: unterminated quoted field"),
                (b'"first\r\nsecond"' + b"," * 16_384,
                 "line 2, record 1, field 16385: worksheet limit of 16384 fields exceeded"),
                (b'"first\nsecond"\n' + b"\n" * 1_048_576,
                 "line 1048578, record 1048577, field 1: worksheet limit of 1048576 records exceeded"),
            ]
            for contents, diagnostic in cases:
                invalid.write_bytes(contents)
                choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", invalid.name)
                term.wait_for(f"Invalid CSV at {diagnostic}")
                term.send(ESC)

        workbook = root / "manual.xlsx"
        write_manual_workbook(workbook)
        original = workbook.read_bytes()
        results = root / "ResultsSheet.csv"
        inputs = root / "InputsSheet.csv"
        with Terminal(binary, root, workbook, environment) as term:
            select_sheet(term, "InputsSheet")
            select_cell(term, "A")
            term.send("4\r")
            select_sheet(term, "ResultsSheet")
            open_export(term)
            term.position("Some formulas have stale or missing results.")
            term.send(ESC)
            assert not results.exists()

            open_export(term)
            term.click("Continue")
            term.wait_for("ResultsSheet.csv")
            term.click(" Export CSV ")
            term.wait_for("Exported ResultsSheet.csv")
            assert read_csv(results) == [["6", "7", "", "11"]]
            term.position("manual.xlsx * | XLSX")
            assert workbook.read_bytes() == original
            term.send(ESC)

            select_sheet(term, "InputsSheet")
            open_export(term)
            term.wait_for("InputsSheet.csv")
            term.click(" Export CSV ")
            term.wait_for("Exported InputsSheet.csv")
            assert read_csv(inputs) == [["4"]]
            term.send(ESC)

            select_sheet(term, "ResultsSheet")
            term.send(F9)
            open_export(term)
            term.wait_for("ResultsSheet.csv")
            term.click(" Export CSV ")
            term.wait_for("Replace ResultsSheet.csv?")
            term.send(ESC)
            assert read_csv(results) == [["6", "7", "", "11"]]
            term.click(" Export CSV ")
            term.wait_for("Replace ResultsSheet.csv?")
            term.send("\r")
            assert read_csv(results) == [["12", "13", "17", "11"]]
            assert workbook.read_bytes() == original

        sparse = root / "sparse.xlsx"
        far_row = 4096
        write_excel_style_fixture(sparse, far_row=far_row)
        with Terminal(binary, root, sparse, environment) as term:
            term.click("Sheet 4┊")
            open_export(term)
            term.wait_for("Sheet 4.csv")
            term.click(" Export CSV ")
            term.wait_for("Exported Sheet 4.csv")
        exported = (root / "Sheet 4.csv").read_bytes()
        rows = exported.splitlines()
        assert len(rows) == far_row
        assert rows[0].startswith(b"second tab,") and rows[0].count(b",") == 1
        assert rows[1:-1] == [b'""'] * (far_row - 2)
        assert rows[-1] == b"," * 16383 + b"9.75"
        run_cell_history(binary, root, environment)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
