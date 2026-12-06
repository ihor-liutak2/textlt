import base64
import csv
import os
from pathlib import Path
import sys
import tempfile
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from editor_context_menu_pty_test import ESC, Terminal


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
        for sheet in workbook.find(tag("sheets")):
            target = targets[sheet.attrib[f"{{{OFFICE_RELS}}}id"]]
            worksheet = ET.fromstring(book.read("xl/" + target))
            cells = {}
            for cell in worksheet.iter(tag("c")):
                assert cell.find(tag("f")) is None
                kind = cell.get("t", "n")
                value = cell.findtext(".//" + tag("t")) if kind == "inlineStr" else cell.findtext(tag("v"))
                cells[cell.attrib["r"]] = (kind, value)
            sheets[sheet.attrib["name"]] = cells
    return sheets


def write_excel_style_fixture(path):
    # Exercise relationships, shared strings, cached results and ignored workbook features.
    def relationships(*entries):
        links = "".join(f'<Relationship Id="{key}" Type="{OFFICE_RELS}/{kind}" Target="{part}"/>'
                        for key, kind, part in entries)
        return f'<Relationships xmlns="{PACKAGE_RELS}">{links}</Relationships>'

    with ZipFile(path, "w", ZIP_DEFLATED) as book:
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
                      '</Types>')
        book.writestr("_rels/.rels", relationships(("root", "officeDocument", "xl/workbook.xml")))
        book.writestr("xl/_rels/workbook.xml.rels", relationships(
            ("rId9", "worksheet", "worksheets/other.xml"), ("rId4", "sharedStrings", "strings.xml"),
            ("rId8", "worksheet", "/xl/worksheets/input.xml"), ("rId5", "worksheet", "worksheets/short.xml"),
            ("styles", "styles", "styles.xml")))
        book.writestr("xl/workbook.xml", f'<workbook xmlns="{SHEET_NS}" xmlns:rel="{OFFICE_RELS}">'
                      '<workbookPr date1904="1"/>'
                      f'<sheets><sheet name="{LONG_SHEET_NAME}" sheetId="8" rel:id="rId8"/>'
                      '<sheet name="Q" sheetId="9" rel:id="rId5"/>'
                      '<sheet name="Sheet 4" sheetId="12" rel:id="rId9"/></sheets></workbook>')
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
                      '</sheetData></worksheet>')
        book.writestr("xl/worksheets/other.xml", f'<worksheet xmlns="{SHEET_NS}"><sheetData>'
                      '<row r="1"><c r="A1" t="inlineStr"><is><t>second tab</t></is></c>'
                      '<c r="B1" t="inlineStr"><is><t>_x005F_x000D_</t></is></c></row>'
                      '<row r="1048576"><c r="XFD1048576"><v>9.75</v></c></row>'
                      '</sheetData></worksheet>')


def choose_cell_action(term, point, action):
    term.click_at(point, button=2)
    x, y = term.wait_for("Format Cell...")
    return term.click_at((x, y + {"Cut": -4, "Copy": -3, "Paste": -2, "Format Cell...": 0}[action]))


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


def choose_file(term, action, dialog_title, filename):
    term.click("File")
    term.click_at(term.wait_for(action))
    term.wait_for(dialog_title)
    for row_number, row in enumerate(term.rows, 1):
        if "FILE" in row.split() and filename in row:
            term.click_at((row.index(filename) + 1, row_number))
            term.send("\r")
            return
    raise AssertionError(f"Missing file in picker: {filename}\n" + "\n".join(term.rows))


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

            column_a, header_y = term.position(" A ")
            column_b, _ = term.position(" B ")
            gutter_edge = column_a - 1
            for width in (25, 12, 10, 15):
                term.drag((column_b - 1, header_y), (column_a + width - 1, header_y))
                column_b, _ = term.position(" B ")
                column_c, _ = term.position(" C ")
                assert column_b - column_a == width and column_c - column_b == 15, term.rows

            _, row_two = term.position("Bob, Jr.")
            term.drag((gutter_edge, row_two + 1), (gutter_edge, row_two + 3))
            assert term.position('line "two"')[1] == row_two + 1
            assert term.position("Alice")[1] == row_two + 4
            term.click_at((column_b + 1, row_two + 2))
            term.position("B2 │")
            term.drag((gutter_edge, row_two + 3), (gutter_edge, row_two + 1))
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
            term.send("\x13")
            term.click_at(term.wait_for("data.xlsx"))
            term.send("\r")
            term.wait_for("data.xlsx | XLSX")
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
            assert "│" in term.rows[row - 1][:-1] and "┼" in term.rows[row], term.rows
            assert "┊" not in term.rows[row - 1] and "┄" not in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" in term.rows[row - 1] and "┄" in term.rows[row]
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" not in term.rows[row - 1] and "┄" in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Show vertical gridlines"))
            term.click_at(term.wait_for("Show horizontal gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "┊" in term.rows[row - 1] and "┄" not in term.rows[row], term.rows
            term.click("Options")
            term.click_at(term.wait_for("Spreadsheet View Settings..."))
            term.click_at(term.wait_for("Use dotted gridlines"))
            term.click("Apply")
            _, row = term.position("Bob, Jr.")
            assert "│" in term.rows[row - 1][:-1] and "┊" not in term.rows[row - 1], term.rows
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
            choose_file(term, " Open... ", "Open File", table.name)
            term.wait_for("Save or close the open document")
            term.send(ESC)
            term.wait_for("data.CSV * | CSV")
            x, y = term.position("data.CSV")
            close_x = term.rows[y - 1].index("┊×", x - 1) + 2
            term.click_at((close_x, y))
            term.wait_for("Save changes to data.CSV before closing?")
            term.click("Don't Save")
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
        write_excel_style_fixture(incoming)
        with Terminal(binary, root, incoming, dict(env, TEXTLT_TERMINAL_CLIPBOARD="1")) as term:
            term.wait_for("incoming.xlsx | XLSX")
            term.position(f"{VISIBLE_SHEET_NAME}┊  Q  ┊  Sheet 4┊  ")
            term.position("Shared value")
            term.position("42")
            term.position("TRUE")
            term.position("#N/A")
            term.click("Q  ┊")
            original = term.wait_for("12.50%")
            _, row_two = term.position("01-02-04")
            term.position("ID 007")
            column_a, header_y = term.position(" A ")
            column_b, _ = term.position(" B ")
            column_c, _ = term.position(" C ")
            column_d, _ = term.position(" D ")
            column_e, _ = term.position(" E ")
            assert column_b - column_a == 25 and column_d - column_c == 10
            term.drag((column_e - 1, header_y), (column_d + 11, header_y))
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
            term.click("Apply")
            assert b"52;c;?" in choose_cell_action(term, cell_b, "Paste")
            terminal_clipboard_reply(term, "1234.50")
            term.wait_for("$1,234.50")

            cell_c = (column_c + 1, original[1])
            choose_cell_action(term, cell_c, "Format Cell...")
            term.wait_for("Cell C1")
            term.click(" Custom")
            term.click("Excel format code")
            term.send('"X"000')
            term.click("Apply")
            assert b"52;c;?" in choose_cell_action(term, cell_c, "Paste")
            terminal_clipboard_reply(term, "7")
            term.wait_for("X007")
            x, y = term.position("Sheet 4┊")
            term.click_at((x + len("Sheet 4"), y))
            term.wait_for("second tab")
            term.position("_x000D_")
            term.click("[+]")
            term.wait_for("Sheet 5*┊")
            term.send("=literal\r")
            term.send("\x13")
            saved = read_xlsx(incoming)
            assert list(saved) == [LONG_SHEET_NAME, "Q", "Sheet 4", "Sheet 5"]
            assert saved["Q"] == {
                "A1": ("n", "0.125"), "A2": ("n", "1"), "B1": ("n", "1234.50"),
                "B2": ("n", "7"), "C1": ("n", "7"), "D1": ("n", "123456"), "D2": ("n", None),
            }
            check_sheet_formats(incoming)
            assert saved[LONG_SHEET_NAME] == {
                "B2": ("inlineStr", "Shared value"), "D2": ("n", "42"),
                "E2": ("b", "1"), "F2": ("e", "#N/A"), "H2": ("d", "2026-12-06"),
            }
            assert saved["Sheet 4"] == {
                "A1": ("inlineStr", "second tab"), "B1": ("inlineStr", "_x005F_x000D_"),
                "XFD1048576": ("n", "9.75"),
            }
            assert saved["Sheet 5"] == {"A1": ("inlineStr", "=literal")}

        with Terminal(binary, root, text, env) as term:
            choose_file(term, " Open... ", "Open File", incoming.name)
            term.wait_for("incoming.xlsx | XLSX")
            term.wait_for("Shared value")
            term.click("Q  ┊")
            term.wait_for("$1,234.50")
            term.position("X007")
            term.click("Sheet 5")
            term.wait_for("=literal")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
