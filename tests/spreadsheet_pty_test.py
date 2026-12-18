import base64
import csv
import os
from pathlib import Path
import re
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ANSI, ESC, Terminal, click_and_close, mouse, wait_for_dialog_close
from open_files_bar_pty_test import resize


SHEET_NS = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
OFFICE_RELS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
PACKAGE_RELS = "http://schemas.openxmlformats.org/package/2006/relationships"
LONG_SHEET_NAME = "年度123456789012345678901Extra"
VISIBLE_SHEET_NAME = "年度123456789012345678901"


def read_xlsx(path):
    def tag(name):
        return f"{{{SHEET_NS}}}{name}"

    sheets = {}
    with ZipFile(path) as book:
        assert book.testzip() is None
        workbook = ET.fromstring(book.read("xl/workbook.xml"))
        relationships = ET.fromstring(book.read("xl/_rels/workbook.xml.rels"))
        targets = {link.attrib["Id"]: link.attrib["Target"] for link in relationships}
        strings = []
        for link in relationships:
            if link.get("Type", "").endswith("/sharedStrings"):
                target = link.get("Target")
                part = target.lstrip("/") if target.startswith("/") else "xl/" + target
                strings = ["".join(node.text or "" for node in item.findall(tag("t"))
                                   + item.findall(tag("r") + "/" + tag("t")))
                           for item in ET.fromstring(book.read(part))]
                break
        for sheet in workbook.find(tag("sheets")):
            target = targets[sheet.attrib[f"{{{OFFICE_RELS}}}id"]]
            part = target.lstrip("/") if target.startswith("/") else "xl/" + target
            worksheet = ET.fromstring(book.read(part))
            cells = {}
            for cell in worksheet.iter(tag("c")):
                kind = cell.get("t", "n")
                value = cell.findtext(".//" + tag("t")) if kind == "inlineStr" else cell.findtext(tag("v"))
                if kind == "s":
                    kind, value = "inlineStr", strings[int(value)]
                if cell.find(tag("f")) is not None:
                    kind, value = "formula", cell.findtext(tag("f"))
                if value is not None:
                    cells[cell.attrib["r"]] = (kind, value)
            sheets[sheet.attrib["name"]] = cells
    return sheets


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


def write_excel_style_fixture(path, *, first_name=LONG_SHEET_NAME, short_name="Q", far_row=1_048_576, drawing=False):
    # Exercise relationships, shared strings, cached results and ignored workbook features.
    def relationships(*entries):
        links = "".join(f'<Relationship Id="{key}" Type="{OFFICE_RELS}/{kind}" Target="{part}"/>'
                        for key, kind, part in entries)
        return f'<Relationships xmlns="{PACKAGE_RELS}">{links}</Relationships>'

    drawing_type = drawing_ref = ""
    if drawing:
        drawing_type = ('<Override PartName="/xl/drawings/drawing1.xml" '
                        'ContentType="application/vnd.openxmlformats-officedocument.drawing+xml"/>')
        drawing_ref = f'<drawing xmlns:r="{OFFICE_RELS}" r:id="rId1"/>'

    with ZipFile(path, "w", ZIP_DEFLATED) as book:
        if drawing:
            book.writestr("xl/worksheets/_rels/short.xml.rels",
                          relationships(("rId1", "drawing", "../drawings/drawing1.xml")))
            book.writestr("xl/drawings/drawing1.xml",
                          '<xdr:wsDr xmlns:xdr="http://schemas.openxmlformats.org/drawingml/2006/spreadsheetDrawing" '
                          'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">'
                          '<xdr:oneCellAnchor><xdr:from><xdr:col>5</xdr:col><xdr:colOff>1200</xdr:colOff>'
                          '<xdr:row>4</xdr:row><xdr:rowOff>300</xdr:rowOff></xdr:from>'
                          '<xdr:ext cx="900000" cy="300000"/><xdr:sp><xdr:nvSpPr>'
                          '<xdr:cNvPr id="2" name="Shape 2"/><xdr:cNvSpPr/></xdr:nvSpPr>'
                          '<xdr:spPr><a:prstGeom prst="rect"><a:avLst/></a:prstGeom><a:noFill/></xdr:spPr>'
                          '<xdr:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr b="1"/><a:t>Sales</a:t>'
                          '</a:r></a:p></xdr:txBody></xdr:sp><xdr:clientData/></xdr:oneCellAnchor></xdr:wsDr>')
        book.writestr("[Content_Types].xml",
                      '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
                      '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                      '<Default Extension="xml" ContentType="application/xml"/>'
                      '<Override PartName="/xl/workbook.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
                      '<Override PartName="/xl/worksheets/input.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
                      '<Override PartName="/xl/worksheets/other.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
                      '<Override PartName="/xl/worksheets/short.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
                      '<Override PartName="/xl/styles.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml"/>'
                      '<Override PartName="/xl/strings.xml" '
                      'ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml"/>'
                      f'{drawing_type}</Types>')
        book.writestr("_rels/.rels", relationships(("root", "officeDocument", "xl/workbook.xml")))
        book.writestr("xl/_rels/workbook.xml.rels", relationships(
            ("rId9", "worksheet", "worksheets/other.xml"), ("rId4", "sharedStrings", "strings.xml"),
            ("rId8", "worksheet", "/xl/worksheets/input.xml"), ("rId5", "worksheet", "worksheets/short.xml"),
            ("styles", "styles", "styles.xml")))
        book.writestr("xl/workbook.xml", f'<workbook xmlns="{SHEET_NS}" xmlns:r="{OFFICE_RELS}">'
                      '<workbookPr date1904="1"/>'
                      f'<sheets><sheet name="{first_name}" sheetId="8" r:id="rId8"/>'
                      f'<sheet name="{short_name}" sheetId="9" r:id="rId5"/>'
                      '<sheet name="Sheet 4" sheetId="12" r:id="rId9"/></sheets></workbook>')
        book.writestr("xl/strings.xml", f'<sst xmlns="{SHEET_NS}"><si>'
                      '<r><t>Shared </t></r><r><t>value</t></r><rPh sb="0" eb="1"><t>ignored</t></rPh>'
                      '</si></sst>')
        book.writestr("xl/worksheets/input.xml", f'<worksheet xmlns="{SHEET_NS}"><sheetData><row r="2">'
                      '<c r="B2" t="s"><v>0</v></c><c r="D2"><f>21*2</f><v>42</v></c>'
                      '<c r="E2" t="b"><v>1</v></c><c r="F2" t="e"><v>#N/A</v></c>'
                      '<c r="G2"><f>21*3</f></c><c r="H2" t="d"><v>2026-12-06</v></c></row></sheetData>'
                      '<mergeCells><mergeCell ref="B2:C2"/></mergeCells></worksheet>')
        book.writestr("xl/styles.xml", f'<styleSheet xmlns="{SHEET_NS}">'
                      '<numFmts count="1"><numFmt numFmtId="167" formatCode="&quot;ID &quot;000"/></numFmts>'
                      '<cellXfs count="5"><xf numFmtId="0"/><xf numFmtId="10"/><xf numFmtId="14"/>'
                      '<xf numFmtId="167"/><xf numFmtId="49"/></cellXfs></styleSheet>')
        book.writestr("xl/worksheets/short.xml", f'<worksheet xmlns="{SHEET_NS}">'
                      '<sheetFormatPr defaultRowHeight="15" defaultColWidth="15"/>'
                      '<cols><col min="1" max="1" width="25.25" customWidth="1"/>'
                      '<col min="3" max="3" width="10" customWidth="1"/>'
                      '<col min="4" max="4" style="2"/></cols>'
                      '<sheetData><row r="1" ht="30" customHeight="1"><c r="A1" s="1"><v>0.125</v></c>'
                      '<c r="D1"><v>123456</v></c></row>'
                      '<row r="2"><c r="A2" s="2"><v>1</v></c><c r="B2" s="3"><v>7</v></c>'
                      '<c r="D2" s="4"/></row><row r="5" ht="42.5" customHeight="1"/>'
                      f'</sheetData>{drawing_ref}</worksheet>')
        book.writestr("xl/worksheets/other.xml", f'<worksheet xmlns="{SHEET_NS}">'
                      '<sheetFormatPr defaultColWidth="15"/><sheetData>'
                      '<row r="1"><c r="A1" t="inlineStr"><is><t>second tab</t></is></c>'
                      '<c r="B1" t="inlineStr"><is><t>_x005F_x000D_</t></is></c></row>'
                      f'<row r="{far_row}"><c r="XFD{far_row}"><v>9.75</v></c></row>'
                      '</sheetData></worksheet>')


def choose_cell_action(term, point, action):
    term.click_at(point, button=2)
    if action in ("Cut", "Copy", "Paste", "Format Cell..."):
        x, y = term.wait_for("Format Cell...")
        return term.click_at((x, y + {"Cut": -4, "Copy": -3, "Paste": -2, "Format Cell...": 0}[action]))
    return term.click_at(term.wait_for(f" {action} "))


def resize_column(term, column, next_column, width):
    left, y = term.position(f" {column} ")
    right, _ = term.position(f" {next_column} ")
    term.drag((right - 1, y), (left + width - 1, y))
    # The press can redraw the old grid before the move and release are rendered.
    term.wait_for_screen(
        f"column {column} to reach width {width}",
        lambda rows: f" {next_column} " in rows[y - 1]
        and term.position(f" {next_column} ") == (left + width, y),
    )


def grid_pixel(output, anchor, offset, column):
    rows = output.split(b"\r\n")
    row_index = max(index for index, row in enumerate(rows) if anchor in ANSI.sub(b"", row))
    line = rows[row_index + offset].decode("utf-8")
    foreground, background = ("default",), ("default",)
    x = 0
    for token in re.findall(r"\x1b\[[0-?]*[ -/]*[@-~]|.", line):
        if token.startswith(ESC):
            if token.endswith("m"):
                code, *value = token[2:-1].split(";")
                if code == "38":
                    foreground = tuple(value)
                elif code == "48":
                    background = tuple(value)
                elif code == "39":
                    foreground = ("default",)
                elif code == "49":
                    background = ("default",)
                elif code.isdigit() and 30 <= int(code) <= 37:
                    foreground = (code[-1],)
                elif code.isdigit() and 40 <= int(code) <= 47:
                    background = (code[-1],)
            continue
        x += 1
        if x == column:
            return token, foreground, background
    raise AssertionError(f"Missing column {column} in {line!r}")


def terminal_clipboard_reply(term, value):
    encoded = base64.b64encode(value.encode()).decode()
    term.send(f"{ESC}]52;c;{encoded}{ESC}\\")


def check_sheet_formats(path):
    def tag(name):
        return f"{{{SHEET_NS}}}{name}"

    with ZipFile(path) as book:
        sheet = ET.fromstring(book.read("xl/worksheets/sheet2.xml"))
        book_xml = ET.fromstring(book.read("xl/workbook.xml"))
        assert book_xml.find(tag("workbookPr")).get("date1904") == "1"
        assert {item.get("min"): float(item.get("width")) for item in sheet.find(tag("cols"))} == {
            "1": 25.25, "3": 10, "4": 12,
        }
        assert {row.get("r"): float(row.get("ht")) for row in sheet.iter(tag("row")) if "ht" in row.attrib} == {
            "1": 30, "2": 30, "5": 42.5,
        }
        defaults = sheet.find(tag("sheetFormatPr"))
        assert float(defaults.get("defaultRowHeight")) == 15 and defaults.get("customHeight", "0") == "0"
        drawing_id = sheet.find(tag("drawing")).get(f"{{{OFFICE_RELS}}}id")
        links = ET.fromstring(book.read("xl/worksheets/_rels/sheet2.xml.rels"))
        link = next(item for item in links if item.get("Id") == drawing_id)
        assert link.get("Target").endswith("drawings/drawing1.xml")
        shape = ET.fromstring(book.read("xl/drawings/drawing1.xml"))
        assert shape.find(".//{*}cNvPr").get("name") == "Shape 2"
        assert shape.find(".//{*}noFill") is not None
        assert shape.find(".//{*}rPr").get("b") == "1" and shape.findtext(".//{*}t") == "Sales"
        assert [int(item.text) for item in shape.find(".//{*}from")] == [5, 1200, 4, 300]
        styles = ET.fromstring(book.read("xl/styles.xml"))
        custom = {item.get("numFmtId"): item.get("formatCode") for item in styles.find(tag("numFmts"))}
        xf = [item.get("numFmtId") for item in styles.find(tag("cellXfs"))]
        formats = {cell.get("r"): xf[int(cell.get("s"))] for cell in sheet.iter(tag("c")) if "s" in cell.attrib}
        assert formats["A1"] == "10"
        assert formats["A2"] == "14"
        assert formats["B1"] == "7"
        assert "D1" not in formats
        assert formats["D2"] == "49"
        assert custom[formats["B2"]] == '"ID "000'
        assert custom[formats["C1"]] == '"X"000'
        first_sheet = ET.fromstring(book.read("xl/worksheets/sheet1.xml"))
        cell = first_sheet.find(f".//{tag('c')}[@r='B2']")
        style = styles.find(tag("cellXfs"))[int(cell.get("s"))]
        assert style.find(tag("alignment")).get("wrapText") == "1"
        border = styles.find(tag("borders"))[int(style.get("borderId"))]
        for side in ("top", "bottom", "left", "right"):
            assert border.find(tag(side)).find(tag("color")).get("indexed") == "65"


def choose_file(term, action, dialog_title, filename, *, expect_close=True):
    term.click("File")
    term.click_at(term.wait_for(action))
    term.wait_for(dialog_title)
    for row_number, row in enumerate(term.rows, 1):
        if "FILE" in row.split() and filename in row:
            term.click_at((row.index(filename) + 1, row_number))
            term.send("\r")
            if expect_close:
                wait_for_dialog_close(term, dialog_title)
            return
    raise AssertionError(f"Missing file in picker: {filename}\n" + "\n".join(term.rows))


def save_csv_as_xlsx(term, filename):
    term.click("File")
    term.click(" Save As... ")
    term.click_at(term.wait_for(filename))
    xlsx_name = Path(filename).with_suffix(".xlsx").name
    term.send(ESC + "[F" + "\x7f" * len(filename) + xlsx_name)
    term.send("\r")
    wait_for_dialog_close(term, "Save As")
    term.wait_for(f"{xlsx_name} | XLSX")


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

            column_a, _ = term.position(" A ")
            gutter_edge = column_a - 1
            for width in (25, 12, 10, 15):
                resize_column(term, "A", "B", width)
                column_b, _ = term.position(" B ")
                column_c, _ = term.position(" C ")
                assert column_b - column_a == width and column_c - column_b == 15, term.rows

            _, row_two = term.position("Bob, Jr.")
            term.drag((gutter_edge, row_two + 1), (gutter_edge, row_two + 3))
            assert term.wait_for('line "two"')[1] == row_two + 1
            assert term.position("Alice")[1] == row_two + 4
            term.click_at((column_b + 1, row_two + 2))
            term.wait_for("B2 │")
            term.drag((gutter_edge, row_two + 3), (gutter_edge, row_two + 1))
            term.wait_for_screen("row 2 to collapse", lambda rows: "Alice" in rows[row_two + 1])
            assert term.position("Alice")[1] == row_two + 2
            assert all('line "two"' not in row for row in term.rows), term.rows
            assert any("* data.CSV" in row for row in term.rows), term.rows

            x, y = term.position("=A1")
            term.click_at((x, y))
            term.position("B2")
            term.send("draft")
            term.send(ESC)
            term.position("=A1")

            term.send("00124\r")
            assert any("* data.CSV" in row for row in term.rows), term.rows
            save_csv_as_xlsx(term, "data.CSV")
            assert read_xlsx(root / "data.xlsx") == {"Sheet 1": {
                "A1": ("inlineStr", "Name"), "B1": ("inlineStr", "Code"), "C1": ("inlineStr", "Comment"),
                "A2": ("inlineStr", "Bob, Jr."), "B2": ("inlineStr", "00124"),
                "C2": ("inlineStr", 'first_x000D_\nline "two"'),
                "A3": ("inlineStr", "Alice"), "B3": ("inlineStr", "00123"), "C3": ("inlineStr", "last"),
            }}
            assert table.read_bytes() == source

            choose_file(term, " Open... ", "Open File", table.name)
            term.wait_for("data.CSV | Plain Text")
            term.position("Name,Code,Comment,")
            assert all("Sheet 1" not in row for row in term.rows), term.rows
            assert table.read_bytes() == source
            choose_file(term, " Import... ", " Import ", table.name)
            term.wait_for("Sheet 1")

            _, row = term.position("Bob, Jr.")
            bob_row = row
            column_b, _ = term.position(" B ")
            # The sidebar separator also uses ┊. Check the actual A/B boundary.
            assert term.rows[row - 1][column_b - 2] == "│" and "┼" in term.rows[row], term.rows
            assert "┄" not in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            _, row = term.position("Bob, Jr.")
            assert term.rows[row - 1][column_b - 2] == "┊" and "┄" in term.rows[row]
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            output = click_and_close(term, "Apply", "Spreadsheet View Settings")
            _, row = term.position("Bob, Jr.")
            assert row == bob_row and term.position(" B ")[0] == column_b
            glyph, fg, bg = grid_pixel(output, b"Bob, Jr.", 0, column_b - 1)
            assert glyph == "┊" and fg == bg
            glyph, fg, bg = grid_pixel(output, b"Bob, Jr.", 1, column_b + 1)
            assert glyph == "┄" and fg != bg
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            term.click_at(term.wait_for("Show horizontal gridlines"))
            output = click_and_close(term, "Apply", "Spreadsheet View Settings")
            _, row = term.position("Bob, Jr.")
            assert row == bob_row and term.position("Alice")[1] == row + 2
            glyph, fg, bg = grid_pixel(output, b"Bob, Jr.", 0, column_b - 1)
            assert glyph == "┊" and fg != bg
            glyph, fg, bg = grid_pixel(output, b"Bob, Jr.", 1, column_b + 1)
            assert glyph == "┄" and fg == bg
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            _, row = term.position("Bob, Jr.")
            assert term.rows[row - 1][column_b - 2] == "│", term.rows
            assert "┼" not in term.rows[row], term.rows

            term.click("notes.txt")
            term.wait_for("plain document")
            term.send("x")
            term.send("\x13")
            text_contents = text.read_text(encoding="utf-8")
            assert text_contents == "xplain document", (text_contents, term.rows)
            term.click("data.CSV")
            term.wait_for("Sheet 1")
            term.position("=A1")
            assert table.read_bytes() == source

            term.click("Alice")
            term.send("draft")
            choose_file(term, " Open... ", "Open File", table.name, expect_close=False)
            term.wait_for("Save or close the open document")
            term.send(ESC)
            wait_for_dialog_close(term, "Open File")
            term.wait_for("data.CSV * | CSV")
            x, y = term.position("data.CSV")
            close_x = term.rows[y - 1].index("┊×", x - 1) + 2
            term.click_at((close_x, y))
            term.wait_for("Save changes to data.CSV before closing?")
            click_and_close(term, "Don't Save", "Save changes to data.CSV")
            term.click("notes.txt")
            term.wait_for("xplain document")
            assert table.read_bytes() == source

            term.click("File")
            term.wait_for(" New Text ")
            term.click(" New Sheet ")
            term.wait_for("● 1: Untitled Sheet | XLSX")
            term.position("Sheet 1")
            term.send("00123")
            term.send("\x13")
            term.click_at(term.wait_for("Untitled.xlsx"))
            term.send("\r")
            term.wait_for("● 1: Untitled.xlsx | XLSX")
            assert read_xlsx(root / "Untitled.xlsx") == {"Sheet 1": {"A1": ("inlineStr", "00123")}}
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
            term.click_at(term.wait_for("wide.xlsx"))
            term.send("\r")
            term.wait_for("wide.xlsx | XLSX")
            workbook = read_xlsx(root / "wide.xlsx")
            assert list(workbook) == ["Sheet 1", "Sheet 2"]
            assert workbook["Sheet 1"]["O60"] == ("inlineStr", "r60c15")
            assert workbook["Sheet 2"] == {"A1": ("inlineStr", "extra"), "H8": ("inlineStr", "far")}
            assert wide.read_bytes() == original

            for index in range(3, 10):
                term.click("[+]")
                term.wait_for(f"Sheet {index}")
            assert all("Sheet 1┊" not in row for row in term.rows), term.rows
            for _ in range(8):
                term.click("[<]")
            term.wait_for("Sheet 1")
            term.click("[>]")
            term.wait_for("Sheet 2")
            assert all("Sheet 1┊" not in row for row in term.rows), term.rows


        incoming = root / "incoming.xlsx"
        write_excel_style_fixture(incoming, drawing=True)
        with Terminal(binary, root, incoming, dict(env, TEXTLT_TERMINAL_CLIPBOARD="1")) as term:
            term.wait_for("incoming.xlsx | XLSX")
            term.position(f"{VISIBLE_SHEET_NAME}┊  Q  ┊  Sheet 4┊  ")
            term.position("Shared value")
            term.position("42")
            term.position("TRUE")
            term.position("#N/A")
            cell_b = term.position("Shared value")
            term.click_at(cell_b)
            term.position("B2:C2 │ Shared value")
            choose_cell_action(term, cell_b, "Unmerge Cells")
            column_b, _ = term.position(" B ")
            resize_column(term, "B", "C", 11)
            choose_cell_action(term, cell_b, "Enable Word Wrap")
            assert "Shared" in term.rows[cell_b[1] - 1] and "value" in term.rows[cell_b[1]]
            choose_cell_action(term, cell_b, "Disable Word Wrap")
            assert "value" not in term.rows[cell_b[1]]
            choose_cell_action(term, cell_b, "Enable Word Wrap")
            for label, offset, x, line in (
                ("Top", -1, cell_b[0], "─"),
                ("Bottom", 2, cell_b[0], "─"),
                ("Left", 0, column_b - 1, "│"),
                ("Right", 0, column_b + 10, "│"),
            ):
                output = choose_cell_action(term, cell_b, f"Hide {label} Border")
                glyph, fg, bg = grid_pixel(output, b"Shared", offset, x)
                assert glyph == line and fg == bg
            neighbor = (column_b + 12, cell_b[1])
            output = choose_cell_action(term, neighbor, "Show Left Border")
            glyph, fg, bg = grid_pixel(output, b"Shared", 0, column_b + 10)
            assert glyph == "│" and fg != bg
            choose_cell_action(term, cell_b, "Hide Right Border")
            term.click("Q  ┊")
            original = term.wait_for("12.50%")
            _, row_two = term.position("1/2/04")
            term.position("ID 007")
            column_a, _ = term.position(" A ")
            column_b, _ = term.position(" B ")
            column_c, _ = term.position(" C ")
            column_d, _ = term.position(" D ")
            assert column_b - column_a == 25 and column_d - column_c == 10
            resize_column(term, "D", "E", 12)
            assert term.position(" E ")[0] - column_d == 12
            term.drag((column_a - 1, row_two + 1), (column_a - 1, row_two + 2))

            output = choose_cell_action(term, original, "Copy")
            assert base64.b64encode(b"0.125") in output
            output = choose_cell_action(term, original, "Cut")
            assert base64.b64encode(b"0.125") in output
            assert all("12.50%" not in row for row in term.rows), term.rows
            assert b"52;c;?" in choose_cell_action(term, original, "Paste")
            terminal_clipboard_reply(term, "0.125")
            term.wait_for("12.50%")

            cell_b = (column_b + 1, original[1])
            choose_cell_action(term, cell_b, "Format Cell...")
            term.wait_for("Cell B1")
            for label in ("General", "Number", "Currency", "Accounting", "Date", "Time",
                          "Percentage", "Fraction", "Scientific", "Text", "Custom"):
                term.position(" " + label)
            term.click(" Currency")
            click_and_close(term, "Apply", "Format Cell")
            assert b"52;c;?" in choose_cell_action(term, cell_b, "Paste")
            terminal_clipboard_reply(term, "1234.50")
            term.wait_for("$1,234.50")

            cell_c = (column_c + 1, original[1])
            choose_cell_action(term, cell_c, "Format Cell...")
            term.wait_for("Cell C1")
            term.click(" Custom")
            term.click("Excel format code")
            term.send('"X"000')
            click_and_close(term, "Apply", "Format Cell")
            assert b"52;c;?" in choose_cell_action(term, cell_c, "Paste")
            terminal_clipboard_reply(term, "7")
            term.wait_for("X007")
            x, y = term.position("Sheet 4┊")
            term.click_at((x + len("Sheet 4"), y))
            term.wait_for("second tab")
            term.position("_x000D_")
            term.click("[+]")
            term.wait_for("Sheet 5*┊")
            term.send("'=literal\r")
            term.send("\x13")
            saved = read_xlsx(incoming)
            assert list(saved) == [LONG_SHEET_NAME, "Q", "Sheet 4", "Sheet 5"]
            assert saved["Q"] == {
                "A1": ("n", "0.125"), "A2": ("n", "1"), "B1": ("n", "1234.5"),
                "B2": ("n", "7"), "C1": ("n", "7"), "D1": ("n", "123456"),
            }
            check_sheet_formats(incoming)
            assert saved[LONG_SHEET_NAME] == {
                "B2": ("inlineStr", "Shared value"), "D2": ("formula", "21*2"),
                "E2": ("b", "1"), "F2": ("e", "#N/A"), "G2": ("formula", "21*3"),
                "H2": ("n", "44900"),
            }
            assert saved["Sheet 4"] == {
                "A1": ("inlineStr", "second tab"), "B1": ("inlineStr", "_x005F_x000D_"),
                "XFD1048576": ("n", "9.75"),
            }
            assert saved["Sheet 5"] == {"A1": ("inlineStr", "=literal")}

        with Terminal(binary, root, text, env) as term:
            choose_file(term, " Open... ", "Open File", incoming.name)
            term.wait_for("incoming.xlsx | XLSX")
            column_b, header_y = term.position(" B ")
            assert "Shared" in term.rows[header_y + 3] and "value" in term.rows[header_y + 4]
            term.click_at((column_b + 1, header_y + 4), button=2)
            term.wait_for("Disable Word Wrap")
            for side in ("Top", "Bottom", "Left", "Right"):
                term.position(f"Show {side} Border")
            term.send(ESC)
            term.click("Q  ┊")
            term.wait_for("$1,234.50")
            term.position("X007")
            term.click("Sheet 5")
            term.wait_for("=literal")


def run_chart(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-chart-") as directory:
        root = Path(directory)
        source = root / "chart.xlsx"
        write_excel_style_fixture(source, far_row=100)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")

        def chart_parts():
            with ZipFile(source) as book:
                return [book.read(part) for part in book.namelist() if re.fullmatch(r"xl/charts/chart\d+.xml", part)]

        with Terminal(binary, root, source, env) as term:
            def command(label):
                term.click(" Sheet ")
                term.click_at(term.wait_for(label))

            workbook_status(term, source, dirty=False)
            term.click("Q  ┊")
            term.drag(term.wait_for("12.50%"), term.position("1/2/04"))
            command("Insert Chart...")
            term.wait_for("A1:A2")
            term.wait_for("Preview")
            term.send(ESC + "[C")
            term.wait_for("Bar ›")
            term.click("Chart title")
            term.send("Income")
            term.wait_for_screen("preview title", lambda rows: sum(r.count("Income") for r in rows) >= 2)
            term.click("Apply")
            workbook_status(term, source, dirty=True)
            term.send("\x1a")
            workbook_status(term, source, dirty=False)
            term.send("\x19")
            save_and_read(term, source)
            original, = chart_parts()
            assert b"Income" in original and b"barChart" in original and b"$A$1:$A$2" in original

            term.send(ESC)
            command("Select Next Chart")
            term.send(ESC + "[C")
            workbook_status(term, source, dirty=True)
            term.send("\x1a")
            workbook_status(term, source, dirty=False)
            term.send("\r")
            term.wait_for("Chart Properties")
            term.click("Style")
            term.click_at(term.wait_for("Horizontal axis"))
            term.send("Discard")
            term.click("Cancel")
            workbook_status(term, source, dirty=False)
            command("Chart Properties...")
            term.click("Style")
            term.click_at(term.wait_for("Horizontal axis"))
            term.send("Year")
            term.click("Series")
            term.click_at(term.wait_for("Label or =A1"))
            term.send("Revenue")
            term.click("Apply")
            workbook_status(term, source, dirty=True)
            term.send("\x1a")
            workbook_status(term, source, dirty=False)
            term.send("\x19")
            save_and_read(term, source)
            edited, = chart_parts()
            assert b"Year" in edited and b"Revenue" in edited and b"Discard" not in edited

            command("Chart Properties...")
            term.click("Delete")
            save_and_read(term, source)
            assert not chart_parts()
            term.send("\x1a")
            save_and_read(term, source)
            assert chart_parts() == [edited]


def run_graphics(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-graphics-") as directory:
        root = Path(directory)
        source = root / "graphics.xlsx"
        write_excel_style_fixture(source, drawing=True)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, source, env) as term:
            # Leave room for the drawing anchored in column F and the sheet scrollbar.
            resize(term, 144)
            workbook_status(term, source, dirty=False)
            term.click("Q  ┊")
            label = term.wait_for("Sales")
            term.click_at(label, button=8)  # Alt + left
            term.wait_for("■")
            term.send(ESC + "[D")
            workbook_status(term, source, dirty=True)
            assert term.position("Sales")[0] < label[0]
            term.send(ESC + "[1;2B")
            save_and_read(term, source)
            with ZipFile(source) as book:
                drawing = ET.fromstring(book.read("xl/drawings/drawing1.xml"))
                assert drawing.findtext(".//{*}col") == "4"
                assert drawing.findtext(".//{*}colOff") == "1200"
                assert int(drawing.find(".//{*}ext").get("cy")) > 300000
                assert drawing.find(".//{*}rPr").get("b") == "1"


def run_tabs(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-tabs-") as directory:
        root = Path(directory)
        source = root / "tabs.xlsx"
        write_excel_style_fixture(source, short_name="É")
        destination = root / "destination.xlsx"
        write_excel_style_fixture(destination, short_name="é")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, source, env) as term:
            term.wait_for("tabs.xlsx | XLSX")
            term.send("\x13")
            original = read_xlsx(source)

            def choose_tab_action(tab, action):
                term.click_at(term.position(tab), button=2)
                term.click_at(term.wait_for(f" {action} "))

            choose_tab_action("É  ┊", "Paste Sheet After")
            term.position("Paste Sheet After")
            term.send(ESC)
            choose_tab_action("É  ┊", "Copy Sheet")
            term.position("Shared value")
            choose_tab_action(VISIBLE_SHEET_NAME, "Paste Sheet After")
            term.wait_for("Sheet 5*┊")
            term.position("12.50%")

            choose_tab_action("É  ┊", "Insert Sheet Before")
            term.wait_for("Sheet 6*┊")
            term.send("inserted\r")
            choose_tab_action("Sheet 5*┊", "Move Sheet Right")
            choose_tab_action("Sheet 4┊", "Move Sheet Left")
            choose_tab_action("É  ┊", "Delete Sheet...")
            term.wait_for('Delete "É" and all its cells?')
            term.send(ESC)
            wait_for_dialog_close(term, "and all its cells?")
            term.position("É  ┊")
            choose_tab_action("É  ┊", "Delete Sheet...")
            term.wait_for('Delete "É" and all its cells?')
            term.send(f"{ESC}[C\r")
            wait_for_dialog_close(term, "and all its cells?")
            assert all("É  ┊" not in row for row in term.rows), term.rows
            term.send("\x13")
            saved = read_xlsx(source)
            assert list(saved) == [LONG_SHEET_NAME, "Sheet 6", "Sheet 5", "Sheet 4"]
            assert saved["Sheet 6"] == {"A1": ("inlineStr", "inserted")}
            assert saved["Sheet 5"] == original["É"]
            assert saved[LONG_SHEET_NAME] == original[LONG_SHEET_NAME]
            assert saved["Sheet 4"] == original["Sheet 4"]
            with ZipFile(source) as book:
                worksheet = ET.fromstring(book.read("xl/worksheets/sheet3.xml"))
                cols = worksheet.find(f"{{{SHEET_NS}}}cols")
                assert cols[0].get("width") == "25.25"

            choose_file(term, " Open... ", "Open File", destination.name)
            term.wait_for("destination.xlsx | XLSX")
            choose_tab_action("Sheet 4┊", "Paste Sheet After")
            term.wait_for("Sheet 5*┊")
            term.send("\x13")
            assert read_xlsx(destination)["Sheet 5"] == original["É"]

            term.click("File")
            term.click_at(term.wait_for(" New Sheet "))
            term.wait_for("Untitled Sheet | XLSX")
            choose_tab_action("Sheet 1┊", "Delete Sheet...")
            term.position("Paste Sheet (different date system)")
            term.position("Delete Sheet...")
            term.send(ESC)
            term.position("Sheet 1┊")


def run_edit_conflict(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-conflict-") as directory:
        root = Path(directory)
        source = root / "conflict.xlsx"
        write_excel_style_fixture(source, first_name="Input")
        original = source.read_bytes()
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, source, env) as term:
            term.wait_for("● 1: conflict.xlsx")
            term.click("Options")
            term.click_at(term.wait_for("View Layout..."))
            term.click_at(term.wait_for("Two columns"))
            term.send(ESC)
            wait_for_dialog_close(term, "Two columns")
            term.send(f"{ESC}[1;3C")
            term.click("conflict.xlsx")
            term.wait_for("● 2: conflict.xlsx")
            term.send(f"{ESC}[1;3D")
            term.wait_for("● 1: conflict.xlsx")
            term.send("draft")
            term.send(f"{ESC}[1;3C")
            term.wait_for("● 2: conflict.xlsx")
            term.send("winner\r")
            term.wait_for("winner")

            term.send("\x13")
            term.wait_for("changed while you were editing")
            term.position("● 1: conflict.xlsx")
            assert source.read_bytes() == original

            term.send("!")
            term.wait_for("draft!")
            term.send("\r")
            term.position("draft!")

            term.click("Q  ┊")
            term.position("draft!")
            assert all("12.50%" not in row for row in term.rows), term.rows

            for action in (" Save As... ", " Save All ", " Close All "):
                term.click("File")
                term.click_at(term.wait_for(action))
                term.position("draft!")
                term.position("● 1: conflict.xlsx")
                assert source.read_bytes() == original

            term.send("\x17")
            term.position("draft!")
            assert all("before closing?" not in row for row in term.rows), term.rows

            term.send(ESC)
            term.wait_for_screen(
                "Escape discards the draft and restores the committed A1 value",
                lambda rows: any("A1 │ winner" in row for row in rows)
                and all("draft!" not in row for row in rows),
            )
            term.send("\x13")
            term.wait_for("conflict.xlsx | XLSX")
            assert read_xlsx(source)["Input"]["A1"] == ("inlineStr", "winner")
            term.send("updated")
            term.send(f"{ESC}[1;3C")
            term.wait_for("● 2: conflict.xlsx")
            term.send("another\r")
            term.send(f"{ESC}[1;3D")
            term.send("\r")
            term.send("\x13")
            term.wait_for("conflict.xlsx | XLSX")
            cells = read_xlsx(source)["Input"]
            assert cells["A1"] == ("inlineStr", "updated")
            assert cells["A2"] == ("inlineStr", "another")

            term.click("Q  ┊")
            term.wait_for("12.50%")


def run_view_settings(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-view-") as directory:
        root = Path(directory)
        source = root / "view.xlsx"
        write_excel_style_fixture(source, first_name="Input")
        original = source.read_bytes()
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, source, env) as term:
            def open_settings():
                term.click("Options")
                term.click_at(term.wait_for("Spreadsheet View Settings..."))
                term.wait_for("Default column width")

            term.wait_for("view.xlsx | XLSX")
            ax, _ = term.position(" A ")
            bx, _ = term.position(" B ")
            original_width = bx - ax
            _, result_row = term.position(" 42 ")

            open_settings()
            term.click("From sheet")
            term.send("2\t\t\t\r")
            term.wait_for("Enter a width from 4 to 255.")
            width_x, width_y = term.position("Default column width")
            term.click_at((width_x + 23, width_y))
            term.send("\x7f19")
            term.click("Show formulas in cells")
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            assert term.position(" B ")[0] - term.position(" A ")[0] == 19, term.rows
            assert term.position("=21*2")[1] == result_row, term.rows

            term.click("Q  ┊")
            term.wait_for("12.50%")
            q_ax, _ = term.position(" A ")
            q_bx, _ = term.position(" B ")
            q_cx, _ = term.position(" C ")
            assert q_bx - q_ax == 25 and q_cx - q_bx == 19, term.rows
            term.click("Input")
            term.wait_for("=21*2")

            open_settings()
            term.click("Show row headers")
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            assert term.position(" A ")[0] == ax - 6, term.rows
            open_settings()
            term.click("Show column headers")
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            assert all(" A " not in row for row in term.rows), term.rows
            formula = term.position("=21*2")
            assert formula[1] == result_row - 1, term.rows
            choose_cell_action(term, formula, "Format Cell...")
            term.wait_for("Format Cell")
            term.send(ESC)
            wait_for_dialog_close(term, "Format Cell")
            term.position("D2 │")

            open_settings()
            term.click("Reset")
            click_and_close(term, "Cancel", "Spreadsheet View Settings")
            term.position("=21*2")
            assert all(" A " not in row for row in term.rows), term.rows

            open_settings()
            term.click("Reset")
            term.position("From sheet")
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            assert term.position(" A ")[0] == ax, term.rows
            assert term.position(" B ")[0] - ax == original_width, term.rows
            assert term.position(" 42 ")[1] == result_row, term.rows
            assert source.read_bytes() == original
            assert all("* view.xlsx" not in row for row in term.rows), term.rows


def run_find_and_rename(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-find-") as directory:
        root = Path(directory)
        source = root / "workbook.xlsx"
        write_excel_style_fixture(source, first_name="Input", far_row=500)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")

        with Terminal(binary, root, source, env) as term:
            term.wait_for("workbook.xlsx | XLSX")
            term.send("\x06")
            term.wait_for("Current sheet")
            assert all("+ Replace" not in row for row in term.rows), term.rows
            term.send("shared")
            term.wait_for("1 match")
            term.send("\r")
            term.wait_for("B2:C2 │")

            term.send("\x06")
            term.send("\x01")
            term.send("9.75")
            term.wait_for("0 matches")
            term.click("Sheet 4┊")
            term.wait_for("1 match")
            term.position("XFD500")
            term.click("Next")
            term.wait_for("XFD500 │")
            term.send(ESC)
            wait_for_dialog_close(term, "Current sheet")

            term.click("Input┊")
            ax, header_y = term.position(" A ")
            term.click_at((ax, header_y + 2))
            term.send("=Q!A1\r")
            term.wait_for("0.125")
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show formulas in cells"))
            click_and_close(term, "Apply", "Spreadsheet View Settings")
            term.send("\x06")
            term.send("\x01")
            term.send("Q!A1")
            term.wait_for("1 match")
            term.send(ESC)
            wait_for_dialog_close(term, "Current sheet")
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Reset"))
            click_and_close(term, "Apply", "Spreadsheet View Settings")

            ex, header_y = term.position(" E ")
            term.click_at((ex + 1, header_y + 2))
            term.send("=Q!A1\r")
            term.click_at((ex + 1, header_y + 2))
            term.send("42\r")
            assert save_and_read(term, source)["Input"]["E1"] == ("n", "42")

            fx, header_y = term.position(" F ")
            term.click_at((fx + 1, header_y + 2))
            term.send("=Q!A1\r")
            term.send("\x1a")
            workbook_status(term, source, dirty=False)

            term.click_at(term.position("Q  ┊"), button=2)
            term.click_at(term.wait_for(" Rename Sheet... "))
            term.wait_for("Rename Sheet")
            term.send(f"{ESC}[F\x7finput\r")
            term.wait_for("A worksheet with this name already exists.")

            term.send(f"{ESC}[F" + "\x7f" * len("Input") + "Bad/Name\r")
            term.wait_for("This name is reserved or contains")
            term.send(f"{ESC}[F" + "\x7f" * len("Bad/Name") + "Résumé 2026\r")
            wait_for_dialog_close(term, "Rename Sheet")
            term.wait_for("Résumé 2026*")
            term.position("0.125")
            saved = save_and_read(term, source)
            assert list(saved) == ["Input", "Résumé 2026", "Sheet 4"]
            assert saved["Input"]["A1"] == ("formula", "'Résumé 2026'!A1")
            assert "F1" not in saved["Input"]

            term.send("\x19")
            assert save_and_read(term, source)["Input"]["F1"] == ("formula", "'Résumé 2026'!A1")
            term.send("\x1a")
            term.send("\x1a")
            assert save_and_read(term, source)["Input"]["E1"] == ("formula", "'Résumé 2026'!A1")
            term.send("\x19")
            assert save_and_read(term, source)["Input"]["E1"] == ("n", "42")

        with Terminal(binary, root, source, env) as term:
            term.click_at(term.wait_for("Résumé 2026┊"))
            term.wait_for("12.50%")
            term.send("\x06")
            term.send("12.50%")
            term.wait_for("1 match")
            term.send("\r")
            term.wait_for("A1 │")


        csv_source = root / "table.csv"
        csv_source.write_text("Label,Amount\nSample,42\n", encoding="utf-8")
        with Terminal(binary, root, csv_source, env) as term:
            term.wait_for("table.csv | Plain Text")
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_source.name)
            term.click_at(term.wait_for("Sheet 1┊"), button=2)
            term.click_at(term.wait_for(" Rename Sheet... "))
            term.send(f"{ESC}[F" + "\x7f" * len("Sheet 1") + "Table data\r")
            wait_for_dialog_close(term, "Rename Sheet")
            term.wait_for("Table data*")
            term.send("\x13")
            term.wait_for("Save As")
            term.click_at(term.wait_for("table.xlsx"))
            term.send("\r")
            wait_for_dialog_close(term, "Save As")
            term.wait_for("table.xlsx | XLSX")
            assert "Table data" in read_xlsx(root / "table.xlsx")
            assert csv_source.read_text(encoding="utf-8") == "Label,Amount\nSample,42\n"


def check_range_workbook(path, expected_locks):
    with ZipFile(path) as book:
        ns = {"s": SHEET_NS}
        sheet = ET.fromstring(book.read("xl/worksheets/sheet1.xml"))
        workbook = ET.fromstring(book.read("xl/workbook.xml"))
        locks = {part for name in workbook.findall(".//s:definedName", ns)
                 if name.get("name") == "_textlt_LockedRanges" and name.get("localSheetId") == "0"
                 for part in name.get("comment", "").split(",")}
        assert locks == expected_locks, locks
        styles = ET.fromstring(book.read("xl/styles.xml"))
        for address, expected_edges in {
            "A1": set(), "B1": {"right"}, "A2": {"bottom"}, "B2": {"bottom", "right"},
        }.items():
            cell = sheet.find(f".//s:c[@r='{address}']", ns)
            style = styles.find("s:cellXfs", ns)[int(cell.attrib["s"])]
            assert style.get("numFmtId") == "7"
            assert style.find("s:alignment", ns).get("wrapText") == "1"
            border = styles.find("s:borders", ns)[int(style.attrib["borderId"])]
            hidden = {side for side in ("left", "right", "top", "bottom")
                      if border.find(f"s:{side}/s:color", ns) is not None}
            assert hidden == expected_edges
        assert sheet.find(".//s:c[@r='C1']", ns).get("s") is None


def run_ranges(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-ranges-") as directory:
        root = Path(directory)
        csv_path = root / "ranges.csv"
        xlsx_path = root / "ranges.xlsx"
        csv_path.write_text("101,202,303\n404,505,606\n707,808,909\n", encoding="utf-8")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        shift_up, shift_down, shift_right, shift_left = (f"{ESC}[1;2{key}" for key in "ABCD")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.wait_for("Sheet 1")
            column_a, header_y = term.position(" A ")
            a1, b2 = (column_a + 1, header_y + 2), term.position("505")
            term.send(shift_down * 14)
            term.position("A1:A15")
            term.position(" 15 ")
            term.send(shift_up * 14)
            term.position("A1 │")
            choose_cell_action(term, a1, "Enable Word Wrap")
            term.click_at(b2)
            term.send(shift_up + shift_left)
            term.position("A1:B2")
            term.send(shift_right)
            term.position("B1:B2")
            term.send(shift_left)
            term.click_at(b2, button=2)
            term.position("A1:B2")
            term.position("Disable Word Wrap")
            term.click(" Enable Word Wrap ")
            choose_cell_action(term, b2, "Hide Bottom Border")
            choose_cell_action(term, a1, "Hide Right Border")
            choose_cell_action(term, a1, "Format Cell...")
            term.wait_for("Range A1:B2")
            term.click(" Currency")
            click_and_close(term, "Apply", "Format Cell")
            choose_cell_action(term, a1, "Lock Range")
            term.position("A1:B2 [Locked]")
            term.click_at(a1)
            term.send(f"blocked{ESC}[3~")
            term.send(f"{ESC}[200~blocked{ESC}[201~")
            term.position("A1 [Locked]")
            term.position("$101.00")
            choose_cell_action(term, a1, "Format Cell...")
            assert all("Cell A1" not in row for row in term.rows)
            term.send(ESC)
            save_csv_as_xlsx(term, "ranges.csv")

        check_range_workbook(xlsx_path, {"A1:B2"})
        with Terminal(binary, root, xlsx_path, env) as term:
            term.wait_for("ranges.xlsx | XLSX")
            term.position("A1 [Locked]")
            b2 = term.position("$505.00")
            choose_cell_action(term, b2, "Unlock Cell")
            term.send("510\r")
            term.position("$510.00")
            term.click_at(b2)
            term.send(shift_up + shift_left)
            term.position("A1:B2 [Partially locked]")
            term.send("\x13")
        check_range_workbook(xlsx_path, {"A1:B1", "A2"})
        assert read_xlsx(xlsx_path)["Sheet 1"]["B2"] == ("n", "510")


def run_range_clipboard(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-clipboard-") as directory:
        root = Path(directory)
        path = root / "clipboard.csv"
        original = [
            ["tab\tinside", 'quote "inside"', "", "keep 1"],
            ["line\r\nbreak", "=literal", "", "keep 2"],
            ["target", "replace", "clear", "keep 3"],
            ["other", "replace", "clear", "keep 4"],
        ]
        with path.open("w", encoding="utf-8", newline="") as stream:
            csv.writer(stream).writerows(original)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   TEXTLT_TERMINAL_CLIPBOARD="1")
        shift_right, shift_down = (f"{ESC}[1;2{key}" for key in "CB")
        tsv = '"tab\tinside"\t"quote ""inside"""\t\n"line\r\nbreak"\t=literal\t'
        pasted = original[0][:3] + ["keep 3"], original[1][:3] + ["keep 4"]
        after_cut = [["", "", "", "keep 1"], ["", "", "", "keep 2"], *pasted]

        def saved_rows():
            with path.open(encoding="utf-8", newline="") as stream:
                return list(csv.reader(stream))

        def save_changes(term):
            term.wait_for("clipboard.csv * | CSV")
            term.send("\x13")
            term.wait_for("clipboard.csv | CSV")
            return saved_rows()

        with Terminal(binary, root, path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", path.name)
            term.wait_for("clipboard.csv | CSV")
            column_a, header_y = term.position(" A ")
            a1 = column_a + 1, header_y + 2
            destination = term.position("target")
            term.click_at(a1)
            term.send(shift_right * 2 + shift_down)
            term.position("A1:C2")
            assert base64.b64encode(tsv.encode()) in choose_cell_action(term, a1, "Copy")

            assert b"52;c;?" in choose_cell_action(term, destination, "Paste")
            terminal_clipboard_reply(term, tsv)
            rows = save_changes(term)
            assert rows == [*original[:2], *pasted]
            term.send("\x1a")
            term.position("target")
            term.position("clipboard.csv * | CSV")
            term.send("\x19")
            term.position("clipboard.csv | CSV")

            term.click_at(a1)
            term.send(shift_right * 2 + shift_down)
            assert base64.b64encode(tsv.encode()) in term.send("\x18")
            rows = save_changes(term)
            assert rows == after_cut

            term.click_at(a1)
            term.send(f"{ESC}[200~partial\t=1+{ESC}[201~")
            term.wait_for("Write formula:")
            assert all("partial" not in row for row in term.rows)
            term.send("\x13")
            assert saved_rows() == after_cut

            external = 'new\t"tab\tagain"\t\r\n"line\r\nbreak"\t"say ""yes"""\t'
            term.send(f"{ESC}[200~{external}{ESC}[201~")
            rows = save_changes(term)
            assert rows == [
                ["new", "tab\tagain", "", "keep 1"],
                ["line\r\nbreak", 'say "yes"', "", "keep 2"],
                *pasted,
            ]
            term.send("\x1a")
            rows = save_changes(term)
            assert rows == after_cut, (after_cut, rows)

            term.click_at(a1)
            assert b"52;c;?" in term.send("\x16")
            term.send(f"{ESC}[C")
            terminal_clipboard_reply(term, "unexpected\tchange")
            term.send("\x13")
            assert saved_rows() == after_cut

            term.click_at(a1)
            term.send(f"{ESC}[200~2\t3\t=SUM(A1:B1)\t'keep 1{ESC}[201~")
            rows = save_changes(term)
            assert rows[0] == ["2", "3", "5", "'keep 1"]


def run_range_clipboard_dates(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-clipboard-dates-") as directory:
        root = Path(directory)
        source = root / "epoch1904.xlsx"
        destination = root / "epoch1900.xlsx"
        write_excel_style_fixture(source)
        with ZipFile(source) as original, ZipFile(destination, "w", ZIP_DEFLATED) as result:
            for name in original.namelist():
                content = original.read(name)
                if name == "xl/workbook.xml":
                    content = content.replace(b'date1904="1"', b'date1904="0"')
                if name == "xl/worksheets/short.xml":
                    content = content.replace(b'r="A2" s="2"><v>1', b'r="A2" s="2"><v>45000')
                result.writestr(name, content)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   TEXTLT_TERMINAL_CLIPBOARD="1")
        with Terminal(binary, root, source, env) as term:
            term.click("Q  ┊")
            term.click("1/2/04")
            term.send(f"{ESC}[1;2C")
            assert base64.b64encode(b"1\t7") in term.send("\x03")
            choose_file(term, " Open... ", "Open File", destination.name)
            term.click("Q  ┊")
            column_a, _ = term.position(" A ")
            _, second_row = term.position("ID 007")
            term.click_at((column_a, second_row))
            assert b"52;c;?" in term.send("\x16")
            terminal_clipboard_reply(term, "1\t7")
            term.position("1/2/04")
            term.send("\x13")
        pasted = read_xlsx(destination)["Q"]
        assert pasted["A2"] == ("n", "1463")
        assert pasted["B2"] == ("n", "7")


def run_formula_copy(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-formula-copy-") as directory:
        root = Path(directory)
        path = root / "copy.xlsx"
        write_excel_style_fixture(path, first_name="Input")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   TEXTLT_TERMINAL_CLIPBOARD="1")

        with Terminal(binary, root, path, env) as term:
            def header(column):
                x, y = term.position(f" {column} ")
                return x + 1, y

            def row_header(row):
                return term.position(f" {row:<5}│")

            def select(column, row):
                term.click_at((header(column)[0], row_header(row)[1]))

            def write(column, row, value):
                select(column, row)
                term.send(value + "\r")

            def clipboard_text(output):
                match = re.search(rb"\x1b\]52;c;([A-Za-z0-9+/=]+)\x1b\\", output)
                assert match, output
                return base64.b64decode(match[1]).decode()

            def paste(output, value):
                assert b"52;c;?" in output
                terminal_clipboard_reply(term, value)

            def axis_action(point, label):
                term.click_at(point, button=2)
                output = term.click_at(term.wait_for(f" {label} "))
                return output + wait_for_dialog_close(term, label)

            term.wait_for("copy.xlsx | XLSX")
            write("B", 1, "=A1+1")
            mixed = "=$A$1+$A2+B$1+B2"
            write("C", 3, mixed)
            write("D", 3, '=SUM(A1:B2)+Q!A$1+N("A1")')

            select("C", 3)
            assert clipboard_text(term.send("\x03")) == mixed
            select("E", 4)
            paste(term.send("\x16"), mixed)
            term.send("\x13")
            assert read_xlsx(path)["Input"]["E4"] == ("formula", "$A$1+$A3+D$1+D3")
            term.send("\x1a")
            term.send("\x13")
            assert "E4" not in read_xlsx(path)["Input"]
            term.send("\x19")

            select("F", 4)
            term.send(f"{ESC}[200~{mixed}{ESC}[201~")
            term.send(ESC)
            term.send("\x13")
            assert "F4" not in read_xlsx(path)["Input"]
            term.send(f"{ESC}[200~{mixed}{ESC}[201~")
            term.send("\r\x13")
            assert read_xlsx(path)["Input"]["F4"] == ("formula", mixed[1:])

            select("C", 3)
            term.send(f"{ESC}[1;2C")
            rectangle = clipboard_text(term.send("\x03"))
            select("C", 5)
            paste(term.send("\x16"), rectangle)

            copied_row = clipboard_text(axis_action(row_header(3), "Copy Row"))
            paste(axis_action(row_header(7), "Paste Row"), copied_row)
            copied_column = clipboard_text(axis_action(header("D"), "Copy Column"))
            paste(axis_action(header("F"), "Paste Column"), copied_column)

            select("B", 1)
            edge = clipboard_text(term.send("\x03"))
            select("A", 1)
            paste(term.send("\x16"), edge)

            select("C", 5)
            moved = clipboard_text(term.send("\x18"))
            select("G", 5)
            paste(term.send("\x16"), moved)

            select("C", 3)
            assert clipboard_text(term.send("\x03")) == mixed
            term.click("Q  ┊")
            select("B", 4)
            paste(term.send("\x16"), mixed)

            select("B", 5)
            paste(term.send("\x16"), "=A2")
            term.send("\r\x13")

        sheets = read_xlsx(path)
        cells = sheets["Input"]
        assert cells["A1"] == ("formula", "#REF!+1")
        assert cells["E4"] == ("formula", "$A$1+$A3+D$1+D3")
        assert "C5" not in cells and cells["G5"] == ("formula", "$A$1+$A4+B$1+B4")
        assert cells["D5"] == ("formula", 'SUM(A3:B4)+Q!A$1+N("A1")')
        assert cells["C7"] == ("formula", "$A$1+$A6+B$1+B6")
        assert cells["F3"] == ("formula", 'SUM(C1:D2)+Q!C$1+N("A1")')
        assert sheets["Q"]["B4"] == ("formula", "$A$1+$A3+A$1+A3")
        assert sheets["Q"]["B5"] == ("formula", "A2")


def run_merge(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-merge-") as directory:
        root = Path(directory)
        csv_path = root / "merge.csv"
        xlsx_path = root / "merge.xlsx"
        csv_path.write_text("Wide value spans columns,extra,other\n,covered,more\nkeep,,\n", encoding="utf-8")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.wait_for("Sheet 1")
            column_a, header_y = term.position(" A ")
            a1, b2 = (column_a + 1, header_y + 2), term.position("covered")
            term.send(mouse(0, b2) + mouse(32, a1))
            term.position("A1:B2")
            term.send(mouse(0, a1, "m"))
            term.position("A1:B2")
            choose_cell_action(term, a1, "Lock Range")
            choose_cell_action(term, b2, "Merge Cells")
            assert all("Merging keeps" not in row for row in term.rows)
            term.send(ESC)
            choose_cell_action(term, a1, "Unlock Range")
            choose_cell_action(term, b2, "Merge Cells")
            term.wait_for("Merging keeps the upper-left")
            term.send("\r")
            wait_for_dialog_close(term, "Merging keeps the upper-left")
            term.position("covered")
            term.position("A1:B2")
            choose_cell_action(term, a1, "Merge Cells")
            term.wait_for("Merging keeps the upper-left")
            term.send("\t\r")
            wait_for_dialog_close(term, "Merging keeps the upper-left")
            assert "Wide value spans columns" in term.rows[a1[1] - 1]
            assert all("covered" not in row for row in term.rows)
            term.click_at((b2[0], a1[1] + 1))
            term.position("A1:B2 │ Wide value spans columns")
            term.send(f"{ESC}[C")
            term.position("C1 │ other")
            term.click_at(b2)
            term.send("new wide content\r")
            save_csv_as_xlsx(term, "merge.csv")

        ns = {"s": SHEET_NS}
        with ZipFile(xlsx_path) as book:
            worksheet = ET.fromstring(book.read("xl/worksheets/sheet1.xml"))
            assert worksheet.find("s:mergeCells/s:mergeCell", ns).get("ref") == "A1:B2"
        assert read_xlsx(xlsx_path)["Sheet 1"] == {
            "A1": ("inlineStr", "new wide content"), "C1": ("inlineStr", "other"),
            "C2": ("inlineStr", "more"), "A3": ("inlineStr", "keep"),
        }
        with Terminal(binary, root, xlsx_path, env) as term:
            term.wait_for("merge.xlsx | XLSX")
            term.position("A1:B2 │ new wide content")
            choose_cell_action(term, b2, "Unmerge Cells")
            term.click_at(b2)
            term.position("B2 │")
            keep = term.position("keep")
            column_b, header_y = term.position(" B ")
            term.drag(keep, (column_b + 1, header_y + 6))
            choose_cell_action(term, keep, "Merge Cells")
            term.position("A3:B3 │ keep")
            term.send("\x13")
        with ZipFile(xlsx_path) as book:
            worksheet = ET.fromstring(book.read("xl/worksheets/sheet1.xml"))
            assert [item.get("ref") for item in worksheet.findall("s:mergeCells/s:mergeCell", ns)] == ["A3:B3"]


def run_fill(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-fill-") as directory:
        root = Path(directory)
        csv_path = root / "fill.csv"
        xlsx_path = root / "fill.xlsx"
        csv_path.write_text(
            "007,I,Y,١,А\n,,,,\n,,,,\n,,,,1.5\n5,10,old,,\n9,6,,,\n20,,,,\n10,,,,\nい,あいうえお,,,\n",
            encoding="utf-8",
        )
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.wait_for("Sheet 1")
            columns = {letter: term.position(f" {letter} ")[0] + 1 for letter in "ABCDE"}
            _, header_y = term.position(" A ")

            def point(column, row):
                return columns[column], header_y + 2 * row

            def fill(source, target):
                term.click_at(point(*source))
                term.drag(term.position("▪"), point(*target))

            term.click_at(point("A", 1))
            handle = term.position("▪")
            term.send(mouse(0, handle) + mouse(32, point("A", 3)))
            term.position("Fill A2:A3")
            term.position("009")
            term.send(ESC)
            term.send(mouse(0, point("A", 3), "m"))
            assert all("009" not in row for row in term.rows)
            fill(("A", 1), ("A", 3))
            term.position("009")

            fill(("B", 1), ("B", 3))
            term.wait_for("Roman Numerals → III")
            term.position("Letters (Latin) → K")
            term.click("Roman Numerals → III")
            term.position(" III ")
            fill(("C", 1), ("C", 3))
            term.position(" AA ")
            fill(("D", 1), ("D", 2))
            term.position(" ٢ ")
            fill(("E", 1), ("E", 2))
            term.click_at(term.wait_for("Letters (Ukrainian) → Б"))
            fill(("E", 4), ("E", 5))
            term.position(" 2.5 ")

            term.drag(point("A", 5), point("B", 5))
            term.drag(term.position("▪"), point("D", 5))
            term.wait_for("Replace 1 existing cell value?")
            term.send("\r")
            wait_for_dialog_close(term, "Replace 1 existing cell value?")
            term.position(" old ")
            term.drag(term.position("▪"), point("D", 5))
            term.wait_for("Replace 1 existing cell value?")
            term.send("\t\r")
            wait_for_dialog_close(term, "Replace 1 existing cell value?")
            term.position(" 20 ")
            term.drag(point("A", 6), point("B", 6))
            term.drag(term.position("▪"), point("D", 6))
            term.position(" 0 ")

            choose_cell_action(term, point("C", 7), "Lock Cell")
            fill(("A", 7), ("C", 7))
            term.wait_for("C7 (locked)")
            term.drag(point("C", 8), point("D", 8))
            choose_cell_action(term, point("C", 8), "Merge Cells")
            fill(("A", 8), ("C", 8))
            term.wait_for("C8 (merged)")
            # Stacked notifications can cover B9 and the fill handle at the right edge of A9.
            term.wait_for_screen(
                "fill warnings to clear",
                lambda rows: all("Fill Series is blocked" not in row for row in rows),
                timeout=10,
            )

            choose_cell_action(term, point("B", 9), "Use Cell as Fill Alphabet")
            fill(("A", 9), ("A", 10))
            term.position(" う ")
            save_csv_as_xlsx(term, "fill.csv")

        cells = read_xlsx(xlsx_path)["Sheet 1"]
        expected = {
            "A2": ("inlineStr", "008"), "A3": ("inlineStr", "009"), "B2": ("inlineStr", "II"),
            "B3": ("inlineStr", "III"), "C2": ("inlineStr", "Z"), "C3": ("inlineStr", "AA"),
            "D2": ("inlineStr", "٢"), "E2": ("inlineStr", "Б"), "C5": ("n", "15"),
            "D5": ("n", "20"), "E5": ("n", "2.5"), "C6": ("n", "3"), "D6": ("n", "0"),
            "A10": ("inlineStr", "う"),
        }
        assert {address: cells[address] for address in expected} == expected
        assert all(address not in cells for address in ("B7", "C7", "B8", "C8"))


def run_visuals(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-visuals-") as directory:
        root = Path(directory)
        csv_path = root / "visual.csv"
        csv_path.write_text("123,Target\n456,\n234,\n", encoding="utf-8")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.wait_for("Sheet 1")

            def command(label):
                term.click_at(term.position(" Sheet "))
                term.click_at(term.wait_for(label))

            end = term.position("234")
            start = (end[0], term.position("Target")[1])
            dest = term.position("Target")
            term.drag(end, start)
            choose_cell_action(term, start, "Format Cell...")
            term.wait_for("Range A1:A3")
            term.click(" Number")
            click_and_close(term, "Apply", "Format Cell")
            term.drag(end, start)
            command("Insert Sparkline...")
            term.wait_for("Destination")
            term.click("Show zero axis")
            click_and_close(term, "Apply", "Insert Sparkline")
            term.click_at(dest)
            command("Sparkline Properties...")
            term.wait_for("Destination")
            term.click("Column")
            click_and_close(term, "Apply", "Sparkline Properties")
            term.drag(end, start)
            command("Conditional Formatting...")
            term.wait_for("New rule")
            term.click("Icons")
            click_and_close(term, "Apply", "Rules Manager")
            term.wait_for("↑ 456")
            term.wait_for("↓ 123")
            term.wait_for("→ 234")
            term.send("\x1a")
            term.wait_for_screen("icons undone", lambda rows: not any("↑ 456" in row for row in rows))
            term.send("\x19")
            term.wait_for("↑ 456")
            command("Conditional Formatting...")
            term.click_at(term.wait_for("Icons   A1:A3"))
            term.click("Symbols")
            click_and_close(term, "Apply", "Rules Manager")
            term.wait_for("✓ 456")
            term.wait_for("✗ 123")
            term.wait_for("! 234")
            command("Conditional Formatting...")
            term.click_at(term.wait_for("Icons   A1:A3"))
            click_and_close(term, "Delete", "Rules Manager")
            term.wait_for_screen("icons deleted", lambda rows: not any("✓ 456" in row for row in rows))
            term.send("\x1a")
            term.wait_for("✓ 456")
            save_csv_as_xlsx(term, csv_path.name)
        with ZipFile(csv_path.with_suffix(".xlsx")) as saved:
            xml = saved.read("xl/worksheets/sheet1.xml")
            assert b'sparklineGroup' in xml and b'type="column"' in xml and b'iconSet' in xml, xml


def run_sort(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-sort-") as directory:
        root = Path(directory)
        csv_path = root / "sort.csv"
        xlsx_path = root / "sort.xlsx"
        csv_path.write_text("Group,Amount,Record,Outside\nbeta,2,Two,keep1\nalpha,10,Ten,keep2\n"
                            "Alpha,3,Three,keep3\n,8,Blank,keep4\n", encoding="utf-8")
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.wait_for("Sheet 1")
            a1, a2, c5 = (term.position(label) for label in ("Group", "beta", "Blank"))

            def command(label):
                term.click_at(term.position(" Sheet "))
                term.click_at(term.wait_for(label))

            def wait_for_records(order, amount):
                def matches(rows):
                    records = [row for row in rows if re.search(r"\b(Two|Ten|Three|Blank)\b", row)]
                    return len(records) == len(order) and all(
                        label in row for label, row in zip(order, records)
                    ) and amount in records[order.index("Ten")]

                term.wait_for_screen(f"records {order} with Ten at {amount}", matches)

            original = ["Two", "Ten", "Three", "Blank"]
            ascending = ["Ten", "Three", "Two", "Blank"]

            b = term.position("Amount")[0]
            b2, b5 = (b, a2[1]), (b, c5[1])
            term.drag(b5, b2)
            choose_cell_action(term, b2, "Format Cell...")
            term.wait_for("Range B2:B5")
            term.click(" Number")
            click_and_close(term, "Apply", "Format Cell")

            term.drag(c5, a2)
            term.position("A2:C5")
            command("Sort Ascending")
            wait_for_records(ascending, "10.00")
            term.click_at((b, term.position("Ten")[1]))
            term.send("11\r")
            wait_for_records(ascending, "11.00")
            term.send("\x1a")
            wait_for_records(ascending, "10.00")
            term.send("\x1a")
            wait_for_records(original, "10.00")
            term.send("\x19")
            wait_for_records(ascending, "10.00")
            term.send("\x19")
            wait_for_records(ascending, "11.00")
            term.drag(c5, a2)
            command("Sort Descending")
            wait_for_records(original, "11.00")

            term.drag(c5, a1)
            command("Custom Sort...")
            term.wait_for("Range A1:C5")
            term.click("Keep first row or column as headers")
            term.click("Add Level")
            term.send("B")
            click_and_close(term, "  Sort  ", "Custom Sort")
            wait_for_records(["Three", "Ten", "Two", "Blank"], "11.00")

            command("Custom Sort...")
            term.wait_for("Range A1:C5")
            term.click("Left to right")
            term.click("Keep first row or column as headers")
            x, y = term.position("Sort by")
            term.click_at((x + 12, y))
            term.send(f"{ESC}[F\x7f2")
            term.click("Descending")
            click_and_close(term, "  Sort  ", "Custom Sort")
            assert term.position("Record")[0] < term.position("Amount")[0], term.rows
            term.send("\x1a")
            term.wait_for_screen(
                "original column order after undo",
                lambda rows: any(0 <= row.find("Amount") < row.find("Record") for row in rows),
            )
            save_csv_as_xlsx(term, "sort.csv")

        cells = read_xlsx(xlsx_path)["Sheet 1"]
        assert [cells[f"C{row}"][1] for row in range(1, 6)] == ["Record", "Three", "Ten", "Two", "Blank"]
        assert [cells[f"B{row}"] for row in range(2, 6)] == [("n", value) for value in ("3", "11", "2", "8")]
        assert [cells[f"D{row}"][1] for row in range(1, 6)] == ["Outside", "keep1", "keep2", "keep3", "keep4"]


def run_sort_regressions(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-sort-edge-cases-") as directory:
        root = Path(directory)
        home = root / "home"
        env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                   XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        csv_path = root / "scores.csv"
        csv_path.write_text(",Score\nBob,20\nAlice,10\n", encoding="utf-8")
        with Terminal(binary, root, csv_path, env) as term:
            choose_file(term, " Import CSV as Sheet... ", "Import CSV as Sheet", csv_path.name)
            term.click_at(term.wait_for(" 20 "))
            term.click(" Sheet ")
            term.click_at(term.wait_for("Sort Ascending"))
            term.wait_for("Select the full range of cells you want to sort.")
            bob, alice = term.position("Bob"), term.position("Alice")
            upper, lower = bob[1] - 1, alice[1] - 1

            def wait_for_scores(first, second, *, inserted=False):
                # The earlier lock warning can remain visible through successful undos.
                offset = lower - upper if inserted else 0
                scores = {"Bob": " 20 ", "Alice": " 10 "}
                term.wait_for_screen(
                    f"{first} followed by {second} starting at row {3 if inserted else 2}",
                    lambda rows: all(name in rows[index + offset] and scores[name] in rows[index + offset]
                                     for index, name in ((upper, first), (lower, second))),
                )

            wait_for_scores("Bob", "Alice")
            term.drag(term.position(" 10 "), bob)
            term.click(" Sheet ")
            term.click_at(term.wait_for("Sort Ascending"))
            wait_for_scores("Alice", "Bob")

            term.click_at(bob)
            choose_cell_action(term, bob, "Lock Cell")
            term.send("\x1a")
            term.wait_for("The sort cannot be replayed")
            wait_for_scores("Alice", "Bob")
            choose_cell_action(term, bob, "Unlock Cell")
            term.send("\x1a")
            wait_for_scores("Bob", "Alice")

            term.send("\x19")
            wait_for_scores("Alice", "Bob")
            ax, _ = term.position(" A ")
            term.click_at((ax - 3, bob[1]), button=2)
            term.click_at(term.wait_for("Insert Row Above"))
            wait_for_scores("Alice", "Bob", inserted=True)
            term.send("\x1a")
            wait_for_scores("Alice", "Bob")
            term.send("\x1a")
            wait_for_scores("Bob", "Alice")

        fixture, dates = root / "fixture.xlsx", root / "dates.xlsx"
        write_excel_style_fixture(fixture)
        date_values = (
            ("2026-01-01", "last"),
            ("2026-01-01T00:15:00+01:00", "before-last"),
            ("2024-12-31T23:30:00-01:00", "after-first"),
            ("2025-01-01T00:00:00Z", "first-utc"),
        )
        rows = "".join(
            f'<row r="{row}"><c r="A{row}" t="d"><v>{date}</v></c>'
            f'<c r="B{row}" t="inlineStr"><is><t>{label}</t></is></c></row>'
            for row, (date, label) in enumerate(date_values, 1)
        )
        part = "xl/worksheets/input.xml"
        with ZipFile(fixture) as source, ZipFile(dates, "w", ZIP_DEFLATED) as output:
            for name in source.namelist():
                output.writestr(name, f'<worksheet xmlns="{SHEET_NS}"><sheetFormatPr defaultColWidth="15"/>'
                                f'<sheetData>{rows}</sheetData></worksheet>' if name == part else source.read(name))

        with Terminal(binary, root, dates, env) as term:
            ax, _ = term.wait_for(" A ")
            _, first_row = term.wait_for(" last ")
            labels = (" last ", "before-last", "after-first", "first-utc")
            row_indices = [term.wait_for(label)[1] - 1 for label in labels]
            assert row_indices == sorted(set(row_indices)), term.rows
            term.drag(term.position("first-utc"), (ax, first_row))
            term.wait_for("A1:B4")
            term.click(" Sheet ")
            term.click_at(term.wait_for("Sort Ascending"))
            # Formulon imports Excel date cells as wall-clock serials.
            expected = ("after-first", "first-utc", " last ", "before-last")
            term.wait_for_screen(
                "dates sorted by wall-clock time",
                lambda rows: all(label in rows[index] for index, label in zip(row_indices, expected)),
            )


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve())
    if sys.argv[2:] == ["ranges"]:
        run_ranges(binary)
        run_merge(binary)
        run_range_clipboard(binary)
        run_range_clipboard_dates(binary)
    elif sys.argv[2:] == ["fill"]:
        run_fill(binary)
    elif sys.argv[2:] == ["chart"]:
        run_chart(binary)
    elif sys.argv[2:] == ["graphics"]:
        run_graphics(binary)
    elif sys.argv[2:] == ["tabs"]:
        run_tabs(binary)
    elif sys.argv[2:] == ["conflict"]:
        run_edit_conflict(binary)
    elif sys.argv[2:] == ["view"]:
        run_view_settings(binary)
    elif sys.argv[2:] == ["find-rename"]:
        run_find_and_rename(binary)
    elif sys.argv[2:] == ["formula-copy"]:
        run_formula_copy(binary)
    elif sys.argv[2:] == ["visuals"]:
        run_visuals(binary)
    elif sys.argv[2:] == ["sort"]:
        run_sort(binary)
        run_sort_regressions(binary)
    else:
        run(binary)
