"""Run with an optional path to Monthly company budget1.xlsx. Only edit a temporary copy."""
import os
from pathlib import Path
import shutil
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZipFile

from spreadsheet_pty_test import (
    ESC, Terminal, click_and_close, mouse, save_and_read, wait_for_dialog_close, write_excel_style_fixture,
)


def table_xml(path, name):
    with ZipFile(path) as book:
        for part in book.namelist():
            if part.startswith("xl/tables/") and part.endswith(".xml"):
                table = ET.fromstring(book.read(part))
                if table.get("displayName") == name:
                    return table
    raise AssertionError(f"Missing table {name}")


def table_dialog(term):
    term.click(" Sheet ")
    term.click(" Insert Table / Table Properties...")


def insert(term, path):
    x, _ = term.position(" A ")
    _, y = term.position(" 1 ")
    term.click_at((x, y))
    term.send("Amount\r3\r1\r")
    _, last = term.position(" 3    │")
    term.drag((x, y), (x, last))
    table_dialog(term)
    term.position("A1:A3")
    click_and_close(term, " Apply ", "Insert Table")
    term.position("▼")
    term.send("\x1a")
    assert all("▼" not in row for row in term.rows)
    term.send("\x19")
    term.click("▼")
    term.position("AutoFilter · Amount")
    click_and_close(term, "Sort Smallest to Largest", "AutoFilter ·")
    cells = save_and_read(term, path)["Inputs"]
    assert cells["A2"] == ("n", "1") and cells["A3"] == ("n", "3"), cells
    assert table_xml(path, "Table1").get("ref") == "A1:A3"
    table_dialog(term)
    term.position("Table Properties")
    term.position("Table1")
    term.send(ESC)


def budget(term, path):
    term.click("Operating Expenses")
    term.click("ACTUAL")
    term.send((ESC + "[C") * 2)
    term.send(ESC + "[1;3B")
    term.position("AutoFilter · DIFFERENCE")
    term.send(ESC)
    wait_for_dialog_close(term, "AutoFilter ·")
    row = next(i for i, line in enumerate(term.rows) if "DIFFERENCE" in line and "▼" in line)
    arrow = term.rows[row].index("▼", term.rows[row].index("DIFFERENCE"))
    term.click_at((arrow + 1, row + 1))
    term.position("AutoFilter · DIFFERENCE")
    term.position("Number Filters")
    term.send("\t " + ESC + "[B ")
    term.position("☑ (675.00)")
    term.position("☐ (400.00)")
    term.click("(Select All)")
    _, top = term.position("☑ (675.00)")
    _, bottom = term.position(" OK ")
    track = term.rows[top - 1].index("┃", term.rows[top - 1].index("675.00")) + 1
    term.click_at((track, bottom - 2))
    assert all("☑ (675.00)" not in row for row in term.rows)
    term.click_at((track, top))
    term.position("☑ (675.00)")
    term.send(mouse(65, (track - 2, top)))
    assert all("☑ (675.00)" not in row for row in term.rows)
    term.send(mouse(64, (track - 2, top)))
    term.position("☑ (675.00)")
    term.drag((track, top), (track, bottom - 2))
    term.position("☑ 500.00")
    term.drag((track, bottom - 2), (track, top))
    term.position("☑ (675.00)")
    click_and_close(term, "Sort Largest to Smallest", "AutoFilter ·")
    cells = save_and_read(term, path)["Operating Expenses"]
    assert "OperatingExpenses" in cells["F5"][1] and "SUBTOTAL" in cells["F25"][1]
    assert cells["B24"][1] == "Cash discounts"
    term.send(ESC + "[1;3B")
    term.click("Search values")
    term.send("675")
    click_and_close(term, " OK ", "AutoFilter ·")
    term.position("◆")
    term.position(" 25 ")
    save_and_read(term, path)
    table = table_xml(path, "OperatingExpenses")
    assert table.get("ref") == "B4:F25" and table.get("totalsRowCount") == "1"
    assert table.find("{*}tableStyleInfo").get("name") == "Monthly Budget"
    assert table.find("{*}tableColumns")[-1].find("{*}calculatedColumnFormula") is not None
    auto = table.find("{*}autoFilter")
    assert auto.get("ref") == "B4:F24"
    assert auto.find("{*}filterColumn").get("colId") == "4"
    assert auto.find(".//{*}filter").get("val") == "(675.00)"


def run(binary, fixture=None):
    with tempfile.TemporaryDirectory(prefix="textlt-tables-") as directory:
        root = Path(directory)
        home = root / "home"
        environment = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                           XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                           XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        path = root / "test.xlsx"
        if fixture:
            shutil.copyfile(fixture, path)
        else:
            write_excel_style_fixture(path, first_name="Inputs")
        with Terminal(str(Path(binary).resolve()), root, path, environment) as term:
            (budget if fixture else insert)(term, path)
        if fixture:
            with Terminal(str(Path(binary).resolve()), root, path, environment) as term:
                term.click("Operating Expenses")
                term.click("ACTUAL")
                term.send((ESC + "[C") * 2)
                term.position("◆")
                term.send(ESC + "[1;3B")
                term.position("☑ (675.00)")
                term.position("☐ (400.00)")
                click_and_close(term, "Clear Filter", "AutoFilter ·")
                term.position(" 5    │")


if __name__ == "__main__":
    run(*sys.argv[1:])
