import io
import json
import os
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal
from spreadsheet_pty_test import (
    OFFICE_RELS, PACKAGE_RELS, SHEET_NS, click_and_close, read_xlsx, write_excel_style_fixture,
)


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
    ET.register_namespace("", SHEET_NS)
    sheet = ET.Element(tag("worksheet"))
    ET.SubElement(sheet, tag("sheetFormatPr"), {"defaultColWidth": "15", "defaultRowHeight": "15"})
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
    for column, value in zip("AB", ("erase me", "keep me")):
        cell = ET.SubElement(row, tag("c"), {"r": f"{column}8", "t": "inlineStr"})
        ET.SubElement(ET.SubElement(cell, tag("is")), tag("t")).text = value
    parts["xl/worksheets/short.xml"] = ET.tostring(sheet)
    with ZipFile(path, "w", ZIP_DEFLATED) as book:
        for name, content in parts.items():
            book.writestr(name, content)


def write_formula_source(path, south_units=7, include_dates=False):
    content_types = "http://schemas.openxmlformats.org/package/2006/content-types"
    styles_override = ('<Override PartName="/xl/styles.xml" ContentType="application/vnd.openxmlformats-'
                       'officedocument.spreadsheetml.styles+xml"/>' if include_dates else "")
    styles_link = (f'<Relationship Id="rId2" Type="{OFFICE_RELS}/styles" Target="styles.xml"/>'
                   if include_dates else "")
    with ZipFile(path, "w", ZIP_DEFLATED) as book:
        book.writestr("[Content_Types].xml", f'<Types xmlns="{content_types}">'
                      '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                      '<Default Extension="xml" ContentType="application/xml"/>'
                      '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument'
                      '.spreadsheetml.sheet.main+xml"/>'
                      '<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-'
                      f'officedocument.spreadsheetml.worksheet+xml"/>{styles_override}</Types>')
        book.writestr("_rels/.rels", f'<Relationships xmlns="{PACKAGE_RELS}">'
                      f'<Relationship Id="rId1" Type="{OFFICE_RELS}/officeDocument" Target="xl/workbook.xml"/>'
                      '</Relationships>')
        book.writestr("xl/_rels/workbook.xml.rels", f'<Relationships xmlns="{PACKAGE_RELS}">'
                      f'<Relationship Id="rId1" Type="{OFFICE_RELS}/worksheet" Target="worksheets/sheet1.xml"/>'
                      f'{styles_link}</Relationships>')
        if include_dates:
            book.writestr("xl/styles.xml", f'<styleSheet xmlns="{SHEET_NS}">'
                          '<cellXfs count="2"><xf numFmtId="0"/><xf numFmtId="14"/></cellXfs></styleSheet>')
        book.writestr("xl/workbook.xml", f'<workbook xmlns="{SHEET_NS}" xmlns:r="{OFFICE_RELS}">'
                      '<sheets><sheet name="Data" sheetId="1" r:id="rId1"/></sheets>'
                      '<calcPr calcMode="autoNoTable"/></workbook>')
        ET.register_namespace("", SHEET_NS)
        sheet = ET.Element(tag("worksheet"))
        data = ET.SubElement(sheet, tag("sheetData"))
        rows = [("Region", "Units", "Sales"), ("North", 12, 24), ("South", south_units, south_units * 2),
                ("North", 8, 16), ("South", 13, 26)]
        if include_dates:
            rows = [row + (day,) for row, day in zip(rows, ("Day", 46023, 46025, 46024, 46026))]
        for number, values in enumerate(rows, 1):
            row = ET.SubElement(data, tag("row"), {"r": str(number)})
            for column, value in zip("ABCD", values):
                cell = ET.SubElement(row, tag("c"), {"r": f"{column}{number}"})
                if isinstance(value, str):
                    cell.set("t", "inlineStr")
                    ET.SubElement(ET.SubElement(cell, tag("is")), tag("t")).text = value
                else:
                    if column == "D":
                        cell.set("s", "1")
                    if column == "C":
                        ET.SubElement(cell, tag("f")).text = f"B{number}*2"
                    ET.SubElement(cell, tag("v")).text = str(value)
        book.writestr("xl/worksheets/sheet1.xml", ET.tostring(sheet))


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


def assert_footer(term, message):
    _, hint_row = term.wait_for(message)
    _, apply_row = term.position("Apply")
    assert hint_row + 1 == apply_row, term.rows


def main(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "sales.xlsx"
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        write_formula_source(path)
        with Terminal(binary, root, path, env) as term:
            term.wait_for("Data┊")
            term.click(" 24 ")
            term.send("=B2*3\r")
            term.wait_for(" 36 ")
            term.send("\x1a")
            term.wait_for(" 24 ")
            term.send("\x19")
            term.wait_for(" 36 ")
            term.click("Region")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            _, source_row = term.wait_for("A1:C5")
            _, rows_row = term.position("Rows")
            assert rows_row == source_row + 2, term.rows
            assert_footer(term, "First row contains field names. Choose Rows or Columns.")
            choose(term, "Rows", "Region")
            choose(term, "Values", "Sales")
            term.click("Additional values")
            choose(term, "Extra field", "Sales")
            choose(term, "Extra calc", "Average")
            term.click("Add value")
            term.wait_for("Average of Sales")
            assert_footer(term, "The preview shows the first value.")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            term.wait_for("Pivot┊")

        with ZipFile(path) as book:
            workbook = ET.fromstring(book.read("xl/workbook.xml"))
            assert workbook.find(tag("calcPr")).get("calcMode") == "autoNoTable"
            data = {cell.get("r"): cell for cell in read_sheet(book, "Data").iter(tag("c"))}
            assert data["C2"].findtext(tag("f")) == "B2*3"
            assert float(data["C2"].findtext(tag("v"))) == 36
            reports = [ET.fromstring(book.read(name)) for name in book.namelist()
                       if "/pivotTables/" in name and name.endswith(".xml")]
            assert len(reports) == 1
            fields = reports[0].find(tag("dataFields"))
            assert [(field.get("name"), field.get("subtotal", "sum")) for field in fields] == [
                ("Sum of Sales", "sum"), ("Average of Sales", "average")]
            numbers = sheet_numbers(read_sheet(book, "Pivot"))
            assert 92 in numbers and 23 in numbers, numbers

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            term.wait_for(" 92 ")
            term.click("Data┊")
            term.click(" 36 ")
            term.send("=B2*4\r")
            term.wait_for(" 48 ")
            term.click("Pivot┊")
            term.click(" Sheet ")
            term.click("Refresh Pivot Table")
            term.wait_for(" 104 ")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("Edit Pivot Table")
            assert_footer(term, "Choose a summary for the selected value")
            choose(term, "Value field", "Average of Sales")
            choose(term, "Summarize", "Max")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for(" 48 ")
            term.send("\x13")
            term.wait_for("Pivot┊")

        with ZipFile(path) as book:
            reports = [ET.fromstring(book.read(name)) for name in book.namelist()
                       if "/pivotTables/" in name and name.endswith(".xml")]
            fields = reports[0].find(tag("dataFields"))
            assert [(field.get("name"), field.get("subtotal", "sum")) for field in fields] == [
                ("Sum of Sales", "sum"), ("Average of Sales", "max")]
            numbers = sheet_numbers(read_sheet(book, "Pivot"))
            assert 104 in numbers and 48 in numbers, numbers

        def data_fields():
            with ZipFile(path) as book:
                report, = [ET.fromstring(book.read(part)) for part in book.namelist()
                           if "/pivotTables/" in part and part.endswith(".xml")]
                fields = report.findall(f"{tag('dataFields')}/{tag('dataField')}")
                return [(field.get("name"), field.get("subtotal", "sum")) for field in fields]

        with Terminal(binary, root, path, env) as term:
            def open_editor():
                term.click(" Sheet ")
                term.click("Pivot Table...")
                term.wait_for("Edit Pivot Table")

            term.click("Pivot┊")
            open_editor()
            term.click("Move down")
            term.click("Move up")
            term.click("Move down")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert data_fields() == [("Average of Sales", "max"), ("Sum of Sales", "sum")]

            open_editor()
            term.click("Remove value")
            click_and_close(term, "Cancel", "Pivot Table")
            term.send("\x13")
            assert data_fields() == [("Average of Sales", "max"), ("Sum of Sales", "sum")]

            open_editor()
            term.click("Remove value")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert data_fields() == [("Sum of Sales", "sum")]
            with ZipFile(path) as book:
                numbers = sheet_numbers(read_sheet(book, "Pivot"))
                assert 104 in numbers and 48 not in numbers, numbers

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("Edit Pivot Table")
            term.position("Sum of Sales")
            assert all("Move up" not in row and "Move down" not in row for row in term.rows)
            term.click("Remove value")
            assert all("Summarize" not in row for row in term.rows)
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert data_fields() == []

            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("Edit Pivot Table")
            choose(term, "Source field", "Sales")
            term.click("Add value")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            assert data_fields() == [("Sum of Sales", "sum")]


def run_conditions(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root / "conditions.xlsx"
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        write_formula_source(path, south_units=30, include_dates=True)

        def edit_pivot(term, section):
            term.click(" Grand ")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("Edit Pivot Table")
            choose(term, "Edit        ", section)

        def apply_and_save(term):
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Pivot*┊")
            term.send("\x13")
            term.wait_for("Pivot┊")

        def regions():
            cells = read_xlsx(path)["Pivot"]
            return [value for _, value in cells.values() if value in ("North", "South")]

        def report_definition():
            with ZipFile(path) as book:
                part, = [part for part in book.namelist() if "/pivotTables/" in part and part.endswith(".xml")]
                return ET.fromstring(book.read(part))

        def filters():
            return report_definition().findall(f"{tag('filters')}/{tag('filter')}")

        def add_condition(term, filter_type, condition, operand, measure=None):
            edit_pivot(term, "Conditions")
            if filter_type != "Value":
                choose(term, "Filter type", filter_type)
            choose(term, "Condition   ", condition)
            if measure:
                choose(term, "Measure", measure)
            open_field(term, "Operand")
            term.send(operand)
            apply_and_save(term)

        with Terminal(binary, root, path, env) as term:
            term.click("Region")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            choose(term, "Rows", "Region")
            choose(term, "Values", "Sales")
            choose(term, "Filter", "Day")
            term.click("Additional values")
            choose(term, "Extra field", "Units")
            term.click("Add value")
            apply_and_save(term)
            assert regions() == ["North", "South"]

            edit_pivot(term, "Fields and filters")
            choose(term, "Sort", "Descending")
            choose(term, "Sort by", "Sum of Sales")
            apply_and_save(term)
            assert regions() == ["South", "North"]
            field = report_definition().find(f"{tag('pivotFields')}/{tag('pivotField')}")
            assert field.get("sortType") == "descending"
            reference = field.find(f".//{tag('autoSortScope')}//{tag('reference')}")
            assert reference.get("field") == "4294967294"
            assert reference.find(tag("x")).get("v") == "0"

            add_condition(term, "Value", "Greater than", "25", "Sum of Units")
            assert regions() == ["South"]
            value_filter, = filters()
            assert value_filter.get("type") == "valueGreaterThan" and value_filter.get("iMeasureFld") == "1"
            add_condition(term, "Label", "Begins with", "S")
            assert regions() == ["South"]
            assert [entry.get("type") for entry in filters()] == ["valueGreaterThan", "captionBeginsWith"]
            assert report_definition().get("multipleFieldFilters", "1") == "1"

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            edit_pivot(term, "Fields and filters")
            term.position("Sum of Sales")
            term.position("Descending")
            click_and_close(term, "Cancel", "Pivot Table")

            edit_pivot(term, "Conditions")
            choose(term, "Filter rule", "Greater than")
            term.position("Region · Sum of Units · Greater than 25")
            term.click("Remove this filter")
            apply_and_save(term)
            assert regions() == ["South"]
            assert [entry.get("type") for entry in filters()] == ["captionBeginsWith"]

            edit_pivot(term, "Conditions")
            choose(term, "Filter rule", "Begins with")
            term.position("Region · Begins with S")
            term.click("Remove this filter")
            apply_and_save(term)
            assert regions() == ["South", "North"]
            assert not filters()

            edit_pivot(term, "Conditions")
            choose(term, "Field       ", "Day")
            choose(term, "Filter type", "Date")
            choose(term, "Condition   ", "Between")
            open_field(term, "Lower bound")
            term.send("2026-01-01")
            open_field(term, "Upper bound")
            term.send("2026-01-02")
            apply_and_save(term)
            assert regions() == ["North"]
            date_filter, = filters()
            assert date_filter.get("type") == "dateBetween" and date_filter.get("fld") == "3"

        with Terminal(binary, root, path, env) as term:
            term.click("Pivot┊")
            edit_pivot(term, "Conditions")
            choose(term, "Filter rule", "Day · Between")
            term.position("Day · Between 2026-01-01 and 2026-01-02")


def run_migration_and_protection(binary):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")

        path = root / "locked.xlsx"
        write_formula_source(path)
        with ZipFile(path) as book:
            parts = {name: book.read(name) for name in book.namelist()}
        workbook = ET.fromstring(parts["xl/workbook.xml"])
        names = ET.Element(tag("definedNames"))
        ET.SubElement(names, tag("definedName"), {"name": "_textlt_LockedRanges", "localSheetId": "0",
            "hidden": "1", "comment": "B9:B12"}).text = "TRUE"
        workbook.insert(1, names)
        ET.register_namespace("", SHEET_NS)
        ET.register_namespace("r", OFFICE_RELS)
        parts["xl/workbook.xml"] = ET.tostring(workbook)
        with ZipFile(path, "w", ZIP_DEFLATED) as book:
            for name, data in parts.items():
                book.writestr(name, data)
        with Terminal(binary, root, path, env) as term:
            term.wait_for("Data┊")
            term.click("Region")
            term.click(" Sheet ")
            term.click("Pivot Table...")
            term.wait_for("A1:C5")
            choose(term, "Rows", "Region")
            choose(term, "Values", "Sales")
            choose(term, "Place in", "Data")
            x, y = term.wait_for("Cell")
            term.click_at((x + 13, y))
            term.send(ESC + "[F" + "\x7f\x7fA8")
            term.click("Apply")
            assert_footer(term, "The pivot destination overlaps locked cells.")
            assert not any("Data*┊" in row for row in term.rows)
            x, y = term.wait_for("Cell")
            term.click_at((x + 13, y))
            term.send(ESC + "[F" + "\x7f\x7fA14")
            click_and_close(term, "Apply", "Pivot Table")
            term.wait_for("Data*┊")
            term.send("\x13")
            term.wait_for("Data┊")
        with ZipFile(path) as book:
            reports = [ET.fromstring(book.read(name)) for name in book.namelist()
                       if "/pivotTables/" in name and name.endswith(".xml")]
            assert [report.find(tag("location")).get("ref") for report in reports] == ["A14:B17"]

        state_path = home / ".config/textlt/document_files.json"
        state_path.parent.mkdir(parents=True, exist_ok=True)
        cells = [{"row": row, "column": col, "text": val, "kind": int(val == "12")}
                 for row, col, val in [(0, 0, "Region"), (0, 1, "Sales"), (1, 0, "North"), (1, 1, "12")]]
        draft = {
            "sheets": [{"name": name, "cells": cells} for name in ("Data", "Pivot")],
            "pivots": [{"name": "PivotTable1", "source": 0, "output": 1, "source_range": "A1:B2",
                        "output_range": "A1:B2", "rows": 0, "values": 1, "summary": 0}],
        }
        entry = {"memory_only": True, "spreadsheet": True, "path": "Untitled", "workbook": draft}
        broken_draft = dict(draft, pivots=[dict(draft["pivots"][0], source=5)])
        state_path.write_text(json.dumps({"opened_files": [entry, dict(entry, workbook=broken_draft)]}))
        with Terminal(binary, root, [], env) as term:
            term.wait_for("Pivot*┊")
            term.click("Pivot*┊")
            term.wait_for("Pivot table")
            state = json.loads(state_path.read_text())
            assert state["opened_files"][1]["workbook"] == broken_draft
            migrated = state["opened_files"][0]["workbook"]
            with ZipFile(io.BytesIO(bytes(migrated["xlsx"]))) as book:
                reports = [ET.fromstring(book.read(name)) for name in book.namelist()
                           if "/pivotTables/" in name and name.endswith(".xml")]
                assert [report.get("name") for report in reports] == ["PivotTable1"]


if __name__ == "__main__":
    if sys.argv[2:] == ["conditions"]:
        run_conditions(sys.argv[1])
    else:
        main(sys.argv[1])
        run_migration_and_protection(sys.argv[1])
