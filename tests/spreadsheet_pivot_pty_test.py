import os
import re
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal
from spreadsheet_pty_test import OFFICE_RELS, SHEET_NS, write_excel_style_fixture


def tag(name):
    return f"{{{SHEET_NS}}}{name}"


def write_source(path):
    write_excel_style_fixture(path, short_name="Data")
    with ZipFile(path) as book:
        parts = {name: book.read(name) for name in book.namelist()}
    rows = [
        ("Region", "Quarter", "Units"),
        ("North", "Q1", 12),
        ("South", "Q1", 7),
        ("North", "Q2", 8),
        ("South", "Q2", 13),
    ]
    sheet = ET.Element(tag("worksheet"))
    data = ET.SubElement(sheet, tag("sheetData"))
    for index, values in enumerate(rows, 1):
        row = ET.SubElement(data, tag("row"), {"r": str(index)})
        for column, value in zip("ABC", values):
            cell = ET.SubElement(row, tag("c"), {"r": column + str(index)})
            if isinstance(value, int):
                ET.SubElement(cell, tag("v")).text = str(value)
            else:
                cell.set("t", "inlineStr")
                ET.SubElement(ET.SubElement(cell, tag("is")), tag("t")).text = value
    parts["xl/worksheets/short.xml"] = ET.tostring(sheet)
    with ZipFile(path, "w", ZIP_DEFLATED) as book:
        for name, content in parts.items():
            book.writestr(name, content)


def open_field(term, label):
    column, row = term.wait_for(label)
    term.click_at((column + 12, row))


def choose(term, label, item):
    open_field(term, label)
    _, row = term.position(label)
    term.read(timeout=0.15)
    col = term.position(label)[0] + 12
    for index in range(row, min(row + 6, len(term.rows))):
        if item in term.rows[index][col - 1:]:
            term.click_at((col + 3, index + 1))
            return
    raise AssertionError((label, item, term.rows))


def assert_pivot(path, expected_total, summary="sum"):
    with ZipFile(path) as book:
        assert book.testzip() is None
        read = lambda name: ET.fromstring(book.read(name))
        workbook = read("xl/workbook.xml")
        sheet = workbook.find(tag("sheets"))[-1]
        assert sheet.get("name") == "Pivot"
        workbook_links = read("xl/_rels/workbook.xml.rels")
        targets = {node.get("Id"): node.get("Target") for node in workbook_links}
        rel_id = f"{{{OFFICE_RELS}}}id"
        target = targets[sheet.get(rel_id)]
        sheet_path = target.lstrip("/") if target.startswith("/") else "xl/" + target
        sheet_rel = str(Path(sheet_path).parent / "_rels" / (Path(sheet_path).name + ".rels"))
        table_part = read(sheet_rel)[0].get("Target").lstrip("/")
        table = read(table_part)
        cache = next(cache for cache in workbook.find(tag("pivotCaches"))
                     if cache.get("cacheId") == table.get("cacheId"))
        assert table.find(tag("dataFields"))[0].get("fld") == "2"
        assert table.find(tag("dataFields"))[0].get("subtotal") == summary
        assert table.find(tag("rowFields"))[0].get("x") == "0"
        assert table.find(tag("colFields"))[0].get("x") == "1"
        cache_part = targets[cache.get(rel_id)].lstrip("/")
        assert read(cache_part).find(".//" + tag("worksheetSource")).attrib == {"ref": "A1:C5", "sheet": "Data"}
        values = {cell.get("r"): cell.findtext(tag("v")) for cell in read(sheet_path).iter(tag("c"))}
        total_cell = table.find(tag("location")).get("ref").split(":")[-1]
        assert values[total_cell] == str(expected_total), values
        assert read("xl/worksheets/input.xml").find(".//" + tag("f")).text == "21*2"
        return {name: book.read(name) for name in book.namelist() if re.search(r"/pivot(?:Cache|Tables)/", name)}


def main(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "sales.xlsx"
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        write_source(path)
        with Terminal(binary, root, path, env) as term:
            term.click("Data┊")
            term.wait_for("Region")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("A1:C5")
            open_field(term, "Rows")
            term.send(ESC)
            term.wait_for("Summarize")
            choose(term, "Rows", "Region")
            choose(term, "Columns", "Quarter")
            choose(term, "Values", "Units")
            term.wait_for("Grand Total")
            term.click("Apply")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            saved_parts = assert_pivot(path, 40)

        with Terminal(binary, root, path, env) as term:
            term.click("Data┊")
            term.click("North")
            term.send("changed\r")
            term.send("\x13")
            assert assert_pivot(path, 40) == saved_parts
            term.click(" South ")
            term.send("more\r")
            term.send("\x13")
            assert assert_pivot(path, 40) == saved_parts
            with ZipFile(path) as book:
                data = book.read("xl/worksheets/short.xml")
                assert b"changed" in data and b"more" in data
            term.click("Pivot┊")
            term.click(" Sheet ")
            term.click("Refresh Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert assert_pivot(path, 40) != saved_parts

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("Edit Pivot Table")
            choose(term, "Summarize", "Count")
            term.click("Apply")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert_pivot(path, 4, summary="count")


if __name__ == "__main__":
    main(sys.argv[1])
