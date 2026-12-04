import os
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory

from editor_context_menu_pty_test import ESC, Terminal, mouse


def click(term, label):
    x, y = term.wait_for(label)
    term.click_at((x + len(label) // 2, y))


def first_result(term):
    for row in term.rows:
        match = re.match(r" Ln (\d+)", row[:28])
        if match:
            return int(match[1])
    raise AssertionError(term.rows)


def run(binary):
    with TemporaryDirectory(prefix="textlt-find-") as directory:
        root = Path(directory)
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text('{"show_file_explorer":false}')
        path = root / "sample.txt"
        path.write_text("left needle right\nÜBER\n" + "needle\n" * 104, encoding="utf-8")
        env = dict(os.environ, HOME=directory, TERM="xterm-256color", COLORTERM="truecolor",
                   XDG_CONFIG_HOME=str(config.parent), XDG_DATA_HOME=str(root / "data"),
                   XDG_CACHE_HOME=str(root / "cache"), XDG_STATE_HOME=str(root / "state"))
        with Terminal(binary, root, path, env, trace=True) as term:
            term.send("\x06")
            term.position("Current document")
            term.send("needle")
            term.position("105 matches")
            term.position("Showing first 100")

            first_y = term.position(" Ln 1")[1]
            term.send(mouse(65, (3, first_y)))
            assert first_result(term) > 1, term.rows

            # Ctrl+R switches mode while Find owns keyboard focus.
            term.send("\x12")
            term.position("Replacement")
            all_x, all_y = term.position(" Replace All ")

            # Eight tabs from the query put focus on Replace All. Typing
            # a letter must neither mutate the document nor start a review.
            for _ in range(8):
                term.send("\t")
            term.send("x")
            term.position("left needle right")
            assert not any("Delete 105 matches?" in row for row in term.rows)
            term.send("\r")
            term.wait_for("Delete 105 matches?")
            term.send(ESC)
            term.position("left needle right")

            # Hidden replacement controls must not retain mouse hitboxes.
            click(term, " − Replace ")
            term.click_at((all_x + 2, all_y))
            term.position("105 matches")
            assert not any("Delete 105 matches?" in row for row in term.rows)
            term.position("left needle right")

            term.send("\x12")
            click(term, " Replace All ")
            term.wait_for("Delete 105 matches?")
            apply_x, apply_y = term.position(" Apply ")
            editor_x, editor_y = term.position("left needle right")
            term.click_at((editor_x + 7, editor_y))
            term.send("X")
            term.wait_for("104 matches")
            assert not any("Delete 105 matches?" in row for row in term.rows)
            term.click_at((apply_x + 1, apply_y))
            term.position("104 matches")
            term.click_at((editor_x + 7, editor_y))
            term.send("\x1a")
            term.wait_for("105 matches")

            click(term, " Replace All ")
            term.wait_for("Delete 105 matches?")
            click(term, " Apply ")
            term.wait_for("0 matches")
            term.wait_for("left  right")

            # Ctrl+F works from Replace, and case folding uses UTF-8.
            term.send("\x06")
            assert not any("Replacement" in row for row in term.rows)
            term.send("\x01")
            term.send("über")
            term.position("1 match")
            term.send(ESC)
            assert not any("Current document" in row for row in term.rows)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
