import io
import os
from pathlib import Path
import re
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from spreadsheet_pivot_pty_test import read_sheet, tag
from spreadsheet_pty_test import (
    ESC, LONG_SHEET_NAME, SHEET_NS, Terminal, wait_for_dialog_close, write_excel_style_fixture,
)


F9 = ESC + "[20~"


def write_manual_workbook(path, calculate_on_save=False):
    write_excel_style_fixture(path, short_name="InputsSheet")
    results = ('<c r="A1"><f>InputsSheet!A1*3</f><v>6</v></c>'
               '<c r="B1"><f>A1+1</f><v>7</v></c>'
               '<c r="C1"><f>A1+5</f></c>'
               '<c r="D1"><f>11</f><v>11</v></c>')
    inputs = '<c r="A1"><v>2</v></c>'
    archive = io.BytesIO(path.read_bytes())
    with ZipFile(archive) as source, ZipFile(path, "w", ZIP_DEFLATED) as target:
        for name in source.namelist():
            payload = source.read(name).decode("utf-8")
            if name == "xl/workbook.xml":
                options = f'<calcPr calcMode="manual" calcOnSave="{int(calculate_on_save)}"/>'
                payload = payload.replace(LONG_SHEET_NAME, "ResultsSheet")
                payload = payload.replace("</workbook>", f"{options}</workbook>")
            if name in ("xl/worksheets/input.xml", "xl/worksheets/short.xml"):
                cells = results if name.endswith("/input.xml") else inputs
                payload = (f'<worksheet xmlns="{SHEET_NS}"><sheetFormatPr defaultColWidth="15"/>'
                           f'<sheetData><row r="1">{cells}</row></sheetData></worksheet>')
            target.writestr(name, payload)


def select_cell(term, column):
    x, _ = term.position(f" {column} ")
    _, y = term.position(" 1 ")
    return term.click_at((x, y))


def select_sheet(term, name):
    _, row = term.position("[+]")
    term.click_at((term.rows[row - 1].index(name) + 1, row))


def assert_cached_values(path, expected, calculate_on_save=False):
    with ZipFile(path) as book:
        sheet = read_sheet(book, "ResultsSheet")
        cells = {cell.get("r"): cell.findtext(tag("v")) for cell in sheet.iter(tag("c"))}
        assert [cells.get(f"{column}1") for column in "ABCD"] == expected, cells
        workbook = ET.fromstring(book.read("xl/workbook.xml"))
        mode = workbook.find(tag("calcPr"))
        assert mode.get("calcMode") == "manual"
        assert mode.get("calcOnSave", "1") == str(int(calculate_on_save))


def assert_shortcut_visible(term):
    term.send(ESC + "OP")
    term.position("Menu shortcuts")
    for _ in range(24):
        rows = [row for row in term.rows if "Recalculate Workbook" in row]
        if rows:
            assert "F9" in rows[0], rows
            break
        term.send((ESC + "[B") * 8)
    else:
        raise AssertionError("Recalculate Workbook was not listed in Keyboard Shortcuts")
    term.send(F9)
    term.position("Captured F9")
    term.send(ESC)
    wait_for_dialog_close(term, "Keyboard Shortcuts")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-recalculation-") as directory:
        root = Path(directory)
        home = root / "home"
        environment = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                           XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                           XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        workbook = root / "manual.xlsx"
        write_manual_workbook(workbook)
        with Terminal(binary, root, workbook, environment) as term:
            assert_shortcut_visible(term)
            select_cell(term, "C")
            term.position("Manual · No result")
            select_sheet(term, "InputsSheet")
            select_cell(term, "A")
            term.send(ESC + "[200~=4" + ESC + "[201~")
            term.send("\r")
            select_sheet(term, "ResultsSheet")
            stale_screen = select_cell(term, "A")
            term.position("Manual · Stale result")
            assert re.search(rb"\x1b\[(?:[0-9]+;)*9(?:;[0-9]+)*m", stale_screen)
            select_cell(term, "B")
            term.position("Manual · Stale result")
            select_cell(term, "D")
            assert all("Stale result" not in row for row in term.rows), term.rows
            term.send("\x13")
            assert_cached_values(workbook, ["6", "7", None, "11"])

            term.send("\x1a")
            term.click(" Sheet ")
            term.click_at(term.wait_for("Recalculate Workbook"))
            wait_for_dialog_close(term, "Recalculate Workbook")
            select_cell(term, "A")
            term.position("Manual")
            assert all("Stale result" not in row for row in term.rows), term.rows
            term.send("\x13")
            assert_cached_values(workbook, ["6", "7", "11", "11"])

            term.send("\x19")
            term.position("Manual · Stale result")
            term.send(F9)
            term.send("\x13")
            assert_cached_values(workbook, ["12", "13", "17", "11"])

            select_sheet(term, "InputsSheet")
            select_cell(term, "A")
            term.send("=ResultsSheet!A1\r")
            select_sheet(term, "ResultsSheet")
            term.send(F9)
            term.position("Circular references in 2 cells.")
            term.send("\x13")
            assert_cached_values(workbook, ["12", "13", "17", "11"])
            term.send("\x1a")
            term.send(F9)
            term.send("\x13")
            assert_cached_values(workbook, ["12", "13", "17", "11"])

        on_save = root / "calculate-on-save.xlsx"
        write_manual_workbook(on_save, calculate_on_save=True)
        with Terminal(binary, root, on_save, environment) as term:
            select_sheet(term, "InputsSheet")
            select_cell(term, "A")
            term.send("3\r")
            select_sheet(term, "ResultsSheet")
            select_cell(term, "A")
            term.position("Manual · Stale result")
            term.send("\x13")
            assert all("Stale result" not in row for row in term.rows), term.rows
            assert_cached_values(on_save, ["9", "10", "14", "11"], calculate_on_save=True)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
