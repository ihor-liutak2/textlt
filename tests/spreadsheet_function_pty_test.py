import json
import os
from pathlib import Path
import sys
import tempfile

from spreadsheet_pty_test import (
    ESC, Terminal, click_and_close, read_xlsx, wait_for_dialog_close, write_excel_style_fixture,
)


def open_function(term):
    term.click(" Sheet ")
    term.click(" Insert Function... ")
    term.wait_for("Recently Used")


def select_function(term, name):
    term.wait_for("Recently Used")
    term.send(name.lower())
    term.wait_for("All Functions")
    term.wait_for(f" {name} ")
    term.send("\r")
    term.wait_for(" Insert ")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-sheet-function-") as directory:
        root = Path(directory)
        home = root / "home"
        environment = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(home / "config"),
                           XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                           XDG_STATE_HOME=str(home / "state"), TERM="xterm-256color", COLORTERM="truecolor")
        workbook = root / "formulas.xlsx"
        write_excel_style_fixture(workbook)

        with Terminal(binary, root, workbook, environment) as term:
            column, _ = term.position(" A ")
            _, first_row = term.position(" 1 ")
            term.click_at((column, first_row))
            term.send("3\r4\r")

            open_function(term)
            term.position("Your recent functions will appear here.")
            term.click("Recently Used")
            term.click("Date & Time")
            term.position(" DATE ")
            term.send(ESC)
            wait_for_dialog_close(term, "Insert Function")

            term.send("text=")
            assert all("f(x)" not in row for row in term.rows), term.rows
            term.send(ESC)
            term.send("=")
            button_x, bar_row = term.position("f(x)")
            assert "=" in term.rows[bar_row - 1][button_x + 3:], term.rows
            term.click_at((button_x, bar_row))
            term.wait_for("Recently Used")
            term.send("sum")
            term.position("All Functions")
            term.position("Adds numbers and ranges.")
            term.send("\r")
            term.click(" Insert ")
            term.position("Enter a value for Number or range.")
            term.click(" Pick cells ")
            term.position("Enter to use")
            term.send(ESC)
            wait_for_dialog_close(term, "Enter to use")
            term.position("Number or range")

            # Tab moves from the argument field to its range picker.
            term.send("\t\r")
            term.position("Enter to use")
            term.drag((column, first_row), (column, first_row + 2))
            term.position("A1:A2")
            term.send("\r")
            wait_for_dialog_close(term, "Enter to use")
            term.position("A1:A2")
            click_and_close(term, " Insert ", "Insert Function")
            term.position("=SUM(A1:A2)")
            term.send("\r")
            assert all("f(x)" not in row for row in term.rows), term.rows

            term.send("=2*()" + ESC + "[D")
            term.click("f(x)")
            select_function(term, "ROUND")
            term.wait_for("Digits")
            term.send("1.25\t\t1")
            click_and_close(term, " Cancel ", "Insert Function")
            term.position("=2*()")

            term.click("f(x)")
            select_function(term, "ABS")
            term.send("1,2")
            term.click(" Insert ")
            term.position("Enter one expression for Number.")
            term.send(ESC)
            wait_for_dialog_close(term, "Insert Function")
            term.position("=2*()")

            term.click("f(x)")
            select_function(term, "ABS")
            term.send("ABS(1,2)")
            term.click(" Insert ")
            term.position("Check the number of arguments in the formula.")
            term.send(ESC)
            wait_for_dialog_close(term, "Insert Function")
            term.position("=2*()")

            term.click("f(x)")
            select_function(term, "ABS")
            term.send("-5")
            click_and_close(term, " Insert ", "Insert Function")
            term.position("=2*(ABS(-5))")
            term.send("\r")
            term.send("\x13")

        cells = next(iter(read_xlsx(workbook).values()))
        assert cells["A3"] == ("formula", "SUM(A1:A2)"), cells
        assert cells["A4"] == ("formula", "2*(ABS(-5))"), cells
        config = home / ".config" / "textlt" / "config.json"
        settings = json.loads(config.read_text())
        assert settings["recent_sheet_functions"] == ["ABS", "SUM"]
        recent = settings["recent_sheet_functions"]
        recent.extend(["AND", "AVERAGE", "COUNT", "DATE", "DAY", "FIND", "IF", "INDEX", "INT",
                       "LEFT", "LEN", "LOWER", "MATCH", "MIN", "MONTH", "NOT", "OR", "RIGHT"])
        config.write_text(json.dumps(settings))

        with Terminal(binary, root, workbook, environment) as term:
            open_function(term)
            assert term.position(" ABS ")[1] < term.position(" SUM ")[1], term.rows
            term.send(ESC)
            wait_for_dialog_close(term, "Insert Function")
            term.click_at((column, first_row + 4))
            term.position("=SUM(A1:A2)")
            term.send((ESC + "[B") * 2)
            open_function(term)
            select_function(term, "MAX")
            term.send("9")
            term.position("Returns the largest number.")
            click_and_close(term, " Insert ", "Insert Function")
            term.send("\r")

        assert json.loads(config.read_text())["recent_sheet_functions"] == ["MAX", *recent[:-1]]


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
