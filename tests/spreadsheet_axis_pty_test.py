import os
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal, mouse
from spreadsheet_pivot_pty_test import tag, write_formula_source, write_source
from spreadsheet_pty_test import OFFICE_RELS, SHEET_NS, read_xlsx


def column_header(term, column):
    x, y = term.position(f" {column} ")
    return x + 1, y


def row_header(term, value):
    x, header = column_header(term, "A")
    for row, line in enumerate(term.rows[header:], header + 1):
        if value in line[x - 1:]:
            return x - 4, row
    raise AssertionError(f"Missing grid cell {value!r}: {term.rows!r}")


def action(term, point, label):
    term.click_at(point, button=2)
    term.click_at(term.wait_for(label))


def run(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "axis.xlsx"
        write_source(path)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")

        with Terminal(binary, root, path, env) as term:
            term.click("Data┊")
            term.click_at(row_header(term, "North"))
            row3 = row_header(term, "South")
            term.send(mouse(4, row3) + mouse(4, row3, "m"))
            term.wait_for("2:3")
            action(term, row3, "Copy 2 Rows")
            row5 = (row3[0], row3[1] + 4)
            action(term, (row5[0], row5[1] - 2), "Paste Row")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["C4"] == ("n", "12") and data["C5"] == ("n", "7"), data

            action(term, column_header(term, "C"), "Cut Column")
            term.send("\x13")
            assert read_xlsx(path)["Data"]["C2"] == ("n", "12")
            action(term, column_header(term, "D"), "Paste Column")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert "C2" not in data and data["D2"] == ("n", "12"), data

            term.click("Quarter")
            term.send("Edited header\r")
            term.send("\x1a")
            term.wait_for("axis.xlsx | XLSX")
            term.position("Quarter")
            term.send("\x1a")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["C2"] == ("n", "12") and "D2" not in data, data
            assert data["B1"] == ("inlineStr", "Quarter"), data
            term.send("\x19")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x19")
            term.send("\x13")
            assert read_xlsx(path)["Data"]["D2"] == ("n", "12")
            assert read_xlsx(path)["Data"]["B1"] == ("inlineStr", "Edited header")

            action(term, column_header(term, "B"), "Insert Column Right")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert "D2" not in data and data["E2"] == ("n", "12"), data
            action(term, column_header(term, "C"), "Delete Column")
            term.send("\x13")
            assert read_xlsx(path)["Data"]["D2"] == ("n", "12")

            first = row_header(term, "Region")
            action(term, first, "Insert Row Above")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert "A1" not in data and data["A2"] == ("inlineStr", "Region"), data
            action(term, first, "Delete Row")
            term.send("\x13")
            assert read_xlsx(path)["Data"]["A1"] == ("inlineStr", "Region")

            term.click_at(row_header(term, "North"), button=2)
            term.wait_for("Paste Row")
            term.send(ESC)
            term.send(ESC + "[200~Imported\t9" + ESC + "[201~")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A2"] == ("inlineStr", "Imported") and data["B2"] == ("inlineStr", "9"), data
            assert data["D2"] == ("n", "12")
            term.send(ESC + "[3~")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert "A2" not in data and "D2" not in data and data["A3"] == ("inlineStr", "South"), data

            action(term, row_header(term, "South"), "Cut Row")
            term.click("Sheet 4┊")
            action(term, row_header(term, "second tab"), "Paste Row")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x13")
            sheets = read_xlsx(path)
            assert "A3" not in sheets["Data"] and sheets["Sheet 4"]["A1"] == ("inlineStr", "South")
            term.send("\x1a")
            term.wait_for("axis.xlsx * | XLSX")
            term.send("\x13")
            sheets = read_xlsx(path)
            assert sheets["Data"]["A3"] == ("inlineStr", "South")
            assert sheets["Sheet 4"]["A1"] == ("inlineStr", "second tab")


def paste_terminal(term, point, contents):
    term.click_at(point, button=2)
    term.wait_for("Paste Row")
    term.send(ESC)
    term.send(ESC + "[200~" + contents + ESC + "[201~")


def run_paste_and_undo_regressions(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "protected.xlsx"
        write_source(path)
        with ZipFile(path) as book:
            parts = {name: book.read(name) for name in book.namelist()}
        workbook = ET.fromstring(parts["xl/workbook.xml"])
        names = ET.SubElement(workbook, tag("definedNames"))
        ET.SubElement(names, tag("definedName"), {"name": "_textlt_LockedRanges", "localSheetId": "1",
            "hidden": "1", "comment": "ZZ3"}).text = "TRUE"
        ET.register_namespace("", SHEET_NS)
        ET.register_namespace("r", OFFICE_RELS)
        parts["xl/workbook.xml"] = ET.tostring(workbook)
        with ZipFile(path, "w", ZIP_DEFLATED) as book:
            for name, contents in parts.items():
                book.writestr(name, contents)

        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   TEXTLT_TERMINAL_CLIPBOARD="1")
        with Terminal(binary, root, path, env) as term:
            term.click("Data┊")
            row2 = row_header(term, "North")
            row3 = row_header(term, "South")
            row4 = row3[0], row3[1] + 2
            row5 = row3[0], row3[1] + 4
            action(term, row2, "Cut Row")
            term.wait_for("Cut 2:2")
            paste_terminal(term, row4, "North\t1\t12")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["C2"] == ("n", "12") and data["C4"] == ("inlineStr", "12"), data

            paste_terminal(term, row3, 'He said "hi"\t"tab\tinside"')
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A3"] == ("inlineStr", 'He said "hi"'), data
            assert data["B3"] == ("inlineStr", "tab\tinside") and data["C3"] == ("n", "7"), data
            with ZipFile(path) as book:
                assert b'comment="ZZ3"' in book.read("xl/workbook.xml")

            column_c, _ = column_header(term, "C")
            term.click_at((column_c, row3[1]))
            term.send("Outside\r")
            term.send("\x1a")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A3"] == ("inlineStr", 'He said "hi"') and data["C3"] == ("n", "7"), data
            term.send("\x1a")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A3"] == ("inlineStr", "South") and data["B3"] == ("n", "1"), data
            assert data["C3"] == ("n", "7"), data

            paste_terminal(term, row5, "Older edit")
            paste_terminal(term, row3, '"Literal quotes"')
            term.send("\x13")
            assert read_xlsx(path)["Data"]["A3"] == ("inlineStr", '"Literal quotes"')
            column_a, _ = column_header(term, "A")
            term.click_at((column_a, row3[1]))
            term.send("Newer cell edit\r")
            term.send("\x1a")
            term.wait_for("protected.xlsx | XLSX")
            term.send("\x1a")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A3"] == ("inlineStr", "South") and data["A5"] == ("inlineStr", "Older edit"), data
            term.send("\x1a")
            term.send("\x13")
            data = read_xlsx(path)["Data"]
            assert data["A3"] == ("inlineStr", "South") and data["A5"] == ("inlineStr", "South"), data


def run_native_failure_regressions(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "references.xlsx"
        write_formula_source(path)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, path, env) as term:
            term.wait_for("Data┊")
            paste_terminal(term, row_header(term, "North"), "Changed\t=1+")
            term.wait_for("Write formula:")
            assert not any("Changed" in row for row in term.rows)
            assert not any("references.xlsx *" in row for row in term.rows)
            action(term, column_header(term, "B"), "Delete Column")
            term.wait_for("#REF!")
            term.send("\x1a")
            term.wait_for("Units")
            term.send("\x13")
            term.wait_for("Data┊")
            data = read_xlsx(path)["Data"]
            assert data["B2"] == ("n", "12")
            assert data["C2"] == ("formula", "B2*2")
            assert data["A2"] == ("inlineStr", "North")


if __name__ == "__main__":
    run(sys.argv[1])
    run_paste_and_undo_regressions(sys.argv[1])
    run_native_failure_regressions(sys.argv[1])
