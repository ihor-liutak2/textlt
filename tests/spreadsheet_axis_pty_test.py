from contextlib import contextmanager, redirect_stdout
import io
import os
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal, mouse
from spreadsheet_pivot_pty_test import tag, write_formula_source, write_source
from spreadsheet_pty_test import OFFICE_RELS, SHEET_NS, read_xlsx


@contextmanager
def traced_terminal(binary, root, path, env):
    print(f"Axis PTY workbook {path.name}", flush=True)
    trace = io.StringIO()
    try:
        with redirect_stdout(trace), Terminal(binary, root, path, env, trace=True) as term:
            yield term
    except Exception:
        print(f"PTY trace for {path.name}\n{trace.getvalue()}", file=sys.stderr, end="")
        raise


def workbook_status(term, path, *, dirty):
    term.wait_for(f"{path.name}{' *' if dirty else ''} | XLSX")


def save_and_read(term, path, *, dirty=True):
    workbook_status(term, path, dirty=dirty)
    # A clean workbook has no status change to acknowledge an explicit save.
    # Keep the old file open so its inode cannot be reused before the rename.
    with path.open("rb") as previous:
        original = os.fstat(previous.fileno())
        term.send("\x13")
        term.wait_for_screen(f"atomic replacement of {path.name}",
                             lambda _: not os.path.samestat(original, path.stat()))
    workbook_status(term, path, dirty=False)
    return read_xlsx(path)


def column_header(term, column):
    x, y = term.position(f" {column} ")
    return x + 1, y


def row_header(term, value):
    x, header = column_header(term, "A")
    for row, line in enumerate(term.rows[header:], header + 1):
        if value in line[x - 1:]:
            return x - 4, row
    raise AssertionError(f"Missing grid cell {value!r}: {term.rows!r}")


def wait_for_grid_row(term, screen_row, *cells):
    def matches(rows):
        if len(rows) < screen_row:
            return False
        visible = rows[screen_row - 1].split("│")[1:1 + len(cells)]
        return tuple(cell.strip() for cell in visible) == cells

    term.wait_for_screen(f"grid at screen row {screen_row} to show {cells!r}", matches)


def action(term, point, label):
    term.click_at(point, button=2)
    term.click_at(term.wait_for(label))
    wait_for_menu_closed(term, label)


def wait_for_menu_closed(term, label):
    term.wait_for_screen(f"menu item {label!r} gone", lambda rows: all(label not in row for row in rows))


def run(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "axis.xlsx"
        write_source(path)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")

        with traced_terminal(binary, root, path, env) as term:
            term.click_at(term.wait_for("Data┊"))
            term.wait_for("Region")
            term.click_at(row_header(term, "North"))
            row3 = row_header(term, "South")
            term.send(mouse(4, row3) + mouse(4, row3, "m"))
            term.wait_for("2:3")
            action(term, row3, "Copy 2 Rows")
            row5 = (row3[0], row3[1] + 4)
            action(term, (row5[0], row5[1] - 2), "Paste Row")
            data = save_and_read(term, path)["Data"]
            assert data["C4"] == ("n", "12") and data["C5"] == ("n", "7"), data

            action(term, column_header(term, "C"), "Cut Column")
            assert save_and_read(term, path, dirty=False)["Data"]["C2"] == ("n", "12")
            action(term, column_header(term, "D"), "Paste Column")
            data = save_and_read(term, path)["Data"]
            assert "C2" not in data and data["D2"] == ("n", "12"), data

            term.click("Quarter")
            term.send("Edited header\r")
            workbook_status(term, path, dirty=True)
            term.send("\x1a")
            workbook_status(term, path, dirty=False)
            term.position("Quarter")
            term.send("\x1a")
            data = save_and_read(term, path)["Data"]
            assert data["C2"] == ("n", "12") and "D2" not in data, data
            assert data["B1"] == ("inlineStr", "Quarter"), data
            term.send("\x19")
            workbook_status(term, path, dirty=True)
            term.send("\x19")
            term.wait_for("Edited head")
            data = save_and_read(term, path)["Data"]
            assert data["D2"] == ("n", "12") and data["B1"] == ("inlineStr", "Edited header"), data

            action(term, column_header(term, "B"), "Insert Column Right")
            data = save_and_read(term, path)["Data"]
            assert "D2" not in data and data["E2"] == ("n", "12"), data
            action(term, column_header(term, "C"), "Delete Column")
            assert save_and_read(term, path)["Data"]["D2"] == ("n", "12")

            first = row_header(term, "Region")
            action(term, first, "Insert Row Above")
            data = save_and_read(term, path)["Data"]
            assert "A1" not in data and data["A2"] == ("inlineStr", "Region"), data
            action(term, first, "Delete Row")
            assert save_and_read(term, path)["Data"]["A1"] == ("inlineStr", "Region")

            paste_terminal(term, row_header(term, "North"), "Imported\t9")
            data = save_and_read(term, path)["Data"]
            assert data["A2"] == ("inlineStr", "Imported") and data["B2"] == ("inlineStr", "9"), data
            assert data["D2"] == ("n", "12")
            term.send(ESC + "[3~")
            data = save_and_read(term, path)["Data"]
            assert "A2" not in data and "D2" not in data and data["A3"] == ("inlineStr", "South"), data

            action(term, row_header(term, "South"), "Cut Row")
            term.click("Sheet 4┊")
            term.wait_for("second tab")
            action(term, row_header(term, "second tab"), "Paste Row")
            sheets = save_and_read(term, path)
            assert "A3" not in sheets["Data"] and sheets["Sheet 4"]["A1"] == ("inlineStr", "South")
            term.send("\x1a")
            sheets = save_and_read(term, path)
            assert sheets["Data"]["A3"] == ("inlineStr", "South")
            assert sheets["Sheet 4"]["A1"] == ("inlineStr", "second tab")


def paste_terminal(term, point, contents):
    term.click_at(point, button=2)
    term.wait_for("Paste Row")
    term.send(ESC)
    wait_for_menu_closed(term, "Paste Row")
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
        with traced_terminal(binary, root, path, env) as term:
            term.click_at(term.wait_for("Data┊"))
            term.wait_for("Region")
            row2 = row_header(term, "North")
            row3 = row_header(term, "South")
            row4 = row3[0], row3[1] + 2
            row5 = row3[0], row3[1] + 4
            action(term, row2, "Cut Row")
            term.wait_for("Cut 2:2")
            paste_terminal(term, row4, "North\t1\t12")
            data = save_and_read(term, path)["Data"]
            assert data["C2"] == ("n", "12") and data["C4"] == ("inlineStr", "12"), data

            paste_terminal(term, row3, 'He said "hi"\t"tab\tinside"')
            data = save_and_read(term, path)["Data"]
            assert data["A3"] == ("inlineStr", 'He said "hi"'), data
            assert data["B3"] == ("inlineStr", "tab\tinside") and data["C3"] == ("n", "7"), data
            with ZipFile(path) as book:
                assert b'comment="ZZ3"' in book.read("xl/workbook.xml")

            column_c, _ = column_header(term, "C")
            term.click_at((column_c, row3[1]))
            term.send("Outside\r")
            workbook_status(term, path, dirty=True)
            wait_for_grid_row(term, row3[1], 'He said "hi"', "tab inside", "Outside")
            term.log("undo the cell edit and verify the saved row paste remains")
            term.send("\x1a")
            wait_for_grid_row(term, row3[1], 'He said "hi"', "tab inside", "7")
            data = save_and_read(term, path, dirty=False)["Data"]
            assert data["A3"] == ("inlineStr", 'He said "hi"') and data["C3"] == ("n", "7"), data
            term.log("undo the earlier row paste and save the restored row")
            term.send("\x1a")
            wait_for_grid_row(term, row3[1], "South", "1", "7")
            assert read_xlsx(path)["Data"] == data, "Undo changed the saved XLSX before Ctrl+S"
            data = save_and_read(term, path)["Data"]
            assert data["A3"] == ("inlineStr", "South") and data["B3"] == ("n", "1"), data
            assert data["C3"] == ("n", "7"), data

            paste_terminal(term, row5, "Older edit")
            term.wait_for("Older edit")
            paste_terminal(term, row3, '"Literal quotes"')
            term.wait_for('"Literal')
            assert save_and_read(term, path)["Data"]["A3"] == ("inlineStr", '"Literal quotes"')
            column_a, _ = column_header(term, "A")
            term.click_at((column_a, row3[1]))
            term.send("Newer cell edit\r")
            workbook_status(term, path, dirty=True)
            term.send("\x1a")
            workbook_status(term, path, dirty=False)
            term.send("\x1a")
            data = save_and_read(term, path)["Data"]
            assert data["A3"] == ("inlineStr", "South") and data["A5"] == ("inlineStr", "Older edit"), data
            term.send("\x1a")
            data = save_and_read(term, path)["Data"]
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
        with traced_terminal(binary, root, path, env) as term:
            term.wait_for("Data┊")
            paste_terminal(term, row_header(term, "North"), "Changed\t=1+")
            term.wait_for("Write formula:")
            assert not any("Changed" in row for row in term.rows)
            assert not any("references.xlsx *" in row for row in term.rows)
            action(term, column_header(term, "B"), "Delete Column")
            term.wait_for("#REF!")
            term.send("\x1a")
            term.wait_for("Units")
            data = save_and_read(term, path, dirty=False)["Data"]
            assert data["B2"] == ("n", "12")
            assert data["C2"] == ("formula", "B2*2")
            assert data["A2"] == ("inlineStr", "North")


if __name__ == "__main__":
    run(sys.argv[1])
    run_paste_and_undo_regressions(sys.argv[1])
    run_native_failure_regressions(sys.argv[1])
