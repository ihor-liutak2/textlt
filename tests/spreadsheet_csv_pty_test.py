import csv
import os
from pathlib import Path
import sys
import tempfile

from spreadsheet_pty_test import ESC, Terminal, choose_file
from spreadsheet_recalculation_pty_test import F9, select_cell, select_sheet, write_manual_workbook


def read_csv(path):
    with path.open(encoding="utf-8", newline="") as stream:
        return list(csv.reader(stream))


def open_export(term):
    term.click(" Sheet ")
    term.click(" Export Sheet as CSV... ")
    term.wait_for("Export Sheet as CSV")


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


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
