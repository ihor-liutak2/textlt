import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal, mouse
from spreadsheet_pty_test import OFFICE_RELS, PACKAGE_RELS, SHEET_NS, write_excel_style_fixture


def tag(name):
    return f"{{{SHEET_NS}}}{name}"


def read_sheet(book, name=None):
    workbook = ET.fromstring(book.read("xl/workbook.xml"))
    sheets = workbook.find(tag("sheets"))
    sheet = sheets[0] if name is None else next(node for node in sheets if node.get("name") == name)
    rel_id = sheet.get(f"{{{OFFICE_RELS}}}id")
    workbook_links = ET.fromstring(book.read("xl/_rels/workbook.xml.rels"))
    target = next(node.get("Target") for node in workbook_links if node.get("Id") == rel_id)
    part = target.lstrip("/") if target.startswith("/") else "xl/" + target
    return ET.fromstring(book.read(part))


def sheet_numbers(sheet):
    return [float(node.findtext(tag("v"))) for node in sheet.iter(tag("c"))
            if node.get("t", "n") == "n" and node.findtext(tag("v")) is not None]


def write_source(path):
    write_excel_style_fixture(path, short_name="Data")
    with ZipFile(path) as book:
        parts = {name: book.read(name) for name in book.namelist()}
    rows = [
        ("Region", "Quarter", "Units"),
        ("North", "1", 12),
        ("South", "1.0", 7),
        ("North", "2", 8),
        ("South", "2.00", 13),
    ]
    sheet = ET.Element(tag("worksheet"))
    data = ET.SubElement(sheet, tag("sheetData"))
    for index, values in enumerate(rows, 1):
        row = ET.SubElement(data, tag("row"), {"r": str(index)})
        for column, value in zip("ABC", values):
            cell = ET.SubElement(row, tag("c"), {"r": column + str(index)})
            if index > 1 and column in "BC":
                ET.SubElement(cell, tag("v")).text = str(value)
            else:
                cell.set("t", "inlineStr")
                ET.SubElement(ET.SubElement(cell, tag("is")), tag("t")).text = value
    row = ET.SubElement(data, tag("row"), {"r": "8"})
    for value in ("erase me", "keep me"):
        cell = ET.SubElement(row, tag("c"), {"t": "inlineStr"})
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


def assert_pivot(path, expected_total, summary="sum", totals=True, style="PivotStyleLight16", caches=1):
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
        assert len(workbook.find(tag("pivotCaches"))) == caches
        cache_parts = [name for name in book.namelist()
                       if re.search(r"/pivotCache/(pivotCacheDefinition|pivotCacheRecords)", name)]
        assert len(cache_parts) == caches * 2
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
        assert table.find(tag("pivotTableStyleInfo")).get("name") == style
        if totals:
            assert total_cell.startswith("D") and values[total_cell] == str(expected_total), values
        else:
            for name in ("rowGrandTotals", "colGrandTotals"):
                assert table.get(name) in ("false", "0")
            for name in ("rowItems", "colItems"):
                assert all(item.get("t") != "grand" for item in table.find(tag(name)))
            assert total_cell.startswith("C") and not any(cell.startswith("D") for cell in values), values
        assert len(read(cache_part).find(tag("cacheFields"))[1].find(tag("sharedItems"))) == 2
        assert read("xl/worksheets/input.xml").find(".//" + tag("f")).text == "21*2"
        return {name: book.read(name) for name in book.namelist() if re.search(r"/pivot(?:Cache|Tables)/", name)}


def main(binary, check_formulon=False):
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
            term.click_at(term.position("Sheet 4┊"), button=2)
            term.click("Delete Sheet...")
            assert all("and all its cells?" not in row for row in term.rows)
            term.send(ESC)
            term.wait_for("Sheet 4┊")
            term.click("Data┊")
            # A header drag must leave an original worksheet's dimensions unchanged.
            column_c, header_row = term.position(" C ")
            edge = (column_c - 2, header_row)
            wider = (edge[0] + 5, edge[1])
            term.send(mouse(0, edge) + mouse(32, wider) + mouse(0, wider, "m"))
            term.click("erase me")
            term.send(ESC + "[3~")
            term.click("North")
            term.send("changed\r")
            term.send("\x13")
            assert assert_pivot(path, 40) == saved_parts
            term.click(" South ")
            term.send("more\r")
            term.send("\x13")
            assert assert_pivot(path, 40) == saved_parts
            with ZipFile(path) as book:
                data = ET.fromstring(book.read("xl/worksheets/short.xml"))
                assert data.find(".//" + tag("cols")) is None
                row = data.find(".//" + tag("row") + "[@r='8']")
                assert [(cell.get("r"), cell.findtext(".//" + tag("t"))) for cell in row] == [("B8", "keep me")]
                assert b"changed" in ET.tostring(data) and b"more" in ET.tostring(data)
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

        with ZipFile(path) as book:
            parts = {name: book.read(name) for name in book.namelist()}
        table_path = next(name for name in parts if re.search(r"/pivotTables/pivotTable[0-9]+\.xml$", name))
        table = ET.fromstring(parts[table_path])
        cache_id = table.get("cacheId")
        shared_path = "xl/pivotTables/shared.xml"
        shared = ET.fromstring(parts[table_path])
        shared.set("name", "SharedCachePivot")
        shared.find(tag("location")).set("ref", "N1:Q6")
        parts[shared_path] = ET.tostring(shared)
        rel_path = Path(table_path).parent / "_rels" / (Path(table_path).name + ".rels")
        parts["xl/pivotTables/_rels/shared.xml.rels"] = parts[rel_path.as_posix()]
        parts["xl/worksheets/_rels/other.xml.rels"] = (
            f'<Relationships xmlns="{PACKAGE_RELS}"><Relationship Id="rId1" '
            f'Type="{OFFICE_RELS}/pivotTable" Target="/{shared_path}"/></Relationships>'
        ).encode()
        content = ET.fromstring(parts["[Content_Types].xml"])
        content_tag = content.tag.split("}")[0] + "}Override"
        ET.SubElement(content, content_tag, {"PartName": "/" + shared_path,
            "ContentType": "application/vnd.openxmlformats-officedocument.spreadsheetml.pivotTable+xml"})
        parts["[Content_Types].xml"] = ET.tostring(content)

        table.set("rowGrandTotals", "0")
        table.set("colGrandTotals", "0")
        table.find(tag("pivotTableStyleInfo")).set("name", "PivotStyleDark3")
        parts[table_path] = ET.tostring(table)
        with ZipFile(path, "w", ZIP_DEFLATED) as book:
            for name, content in parts.items():
                book.writestr(name, content)

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            term.click(" Sheet ")
            term.click("Refresh Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert_pivot(path, None, summary="count", totals=False, style="PivotStyleDark3", caches=2)
            with ZipFile(path) as book:
                assert book.read(shared_path) == parts[shared_path]
                workbook = ET.fromstring(book.read("xl/workbook.xml"))
                assert any(cache.get("cacheId") == cache_id for cache in workbook.find(tag("pivotCaches")))

        if check_formulon:
            result = subprocess.run(
                [binary, "--formulon-check", str(path)], capture_output=True, text=True, timeout=15
            )
            assert result.returncode == 0, result.stderr
            assert "retained 2 pivot table(s)" in result.stdout, result.stdout

            write_source(path)
            with Terminal(binary, root, path, env) as term:
                term.click("Data┊")
                term.click(" Sheet ")
                term.click("Pivot Table...")
                term.wait_for("A1:C5")
                choose(term, "Rows", "Region")
                choose(term, "Columns", "Quarter")
                choose(term, "Values", "Units")
                term.click("Additional values")
                choose(term, "Extra field", "Units")
                choose(term, "Extra calc", "Average")
                term.click("Add value")
                term.wait_for("Average of Units")
                term.click("Apply")
                term.wait_for("Pivot*┊")
                term.send("\x13")
                term.wait_for("Pivot┊")

            with Terminal(binary, root, path, env) as term:
                term.click("Data┊")
                column, header = term.wait_for("Units")
                term.click_at((column, header + 1))
                term.send("32\r")
                term.click("Pivot┊")
                term.click(" Sheet ")
                term.click("Refresh Pivot Table")
                term.wait_for("Pivot*┊")
                term.send("\x13")
                term.wait_for("Pivot┊")

            with ZipFile(path) as book:
                numbers = sheet_numbers(read_sheet(book, "Pivot"))
                assert 60 in numbers and 15 in numbers, numbers
                reports = [ET.fromstring(book.read(name)) for name in book.namelist()
                           if re.search(r"/pivotTables/[^/]+\.xml$", name)]
                assert {node.get("name") for node in reports} == {"PivotTable1"}
                report = next(node for node in reports if node.get("name") == "PivotTable1")
                assert len(report.find(tag("dataFields"))) == 2
                original = read_sheet(book)
                date_cell = next(node for node in original.iter(tag("c")) if node.get("r") == "H2")
                assert date_cell.get("t") == "d" and date_cell.findtext(tag("v")) == "2026-12-06"
                assert "21*2" in {node.text for node in original.iter(tag("f"))}

            with Terminal(binary, root, path, env) as term:
                term.click("Pivot┊")
                term.click(" Sheet ")
                term.click("Pivot Table...")
                term.wait_for("Edit Pivot Table")
                choose(term, "Value field", "Average of Units")
                choose(term, "Summarize", "Max")
                term.click("Apply")
                term.wait_for("Pivot*┊")
                term.send("\x13")
                term.wait_for("Pivot┊")

            with ZipFile(path) as book:
                report_path = next(name for name in book.namelist()
                                   if re.search(r"/pivotTables/[^/]+\.xml$", name))
                updated = ET.fromstring(book.read(report_path))
                fields = updated.find(tag("dataFields"))
                assert [(field.get("name"), field.get("subtotal", "sum")) for field in fields] == [
                    ("Sum of Units", "sum"), ("Average of Units", "max")]
                numbers = sheet_numbers(read_sheet(book, "Pivot"))
                assert 60 in numbers and 32 in numbers and 15 not in numbers, numbers
                for child in ("rowFields", "colFields", "pivotTableStyleInfo"):
                    assert ET.tostring(updated.find(tag(child))) == ET.tostring(report.find(tag(child)))


if __name__ == "__main__":
    main(sys.argv[1], len(sys.argv) > 2 and sys.argv[2] == "ON")
