import base64
import fcntl
import json
import os
from pathlib import Path
import signal
import struct
import sys
import tempfile
import termios

import editor_context_menu_pty_test as pty_test
from editor_context_menu_pty_test import ESC, Terminal, mouse


F11 = f"{ESC}[23~"


def open_search(term, expected="Enter a query to search."):
    term.click(" Edit ")
    term.click_at(term.wait_for("Search in Files..."))
    term.wait_for(expected)


def replace_query(term, previous, query):
    term.send("\x7f" * len(previous) + query + "\r")


def resize(term, columns, rows, expected):
    old_size = pty_test.WIDTH, pty_test.HEIGHT
    try:
        pty_test.WIDTH, pty_test.HEIGHT = columns, rows
        fcntl.ioctl(term.fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, columns, 0, 0))
        os.kill(term.process.pid, signal.SIGWINCH)
        term.read()
        return term.wait_for(expected)
    finally:
        pty_test.WIDTH, pty_test.HEIGHT = old_size


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-search-files-") as directory:
        root = Path(directory).resolve()
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text('{"show_file_explorer":false}')
        (config / "search_file_filter.json").write_text(json.dumps({
            "python_presets_added": True,
            "web_project_presets_added": True,
            "filters": [
                {"name": "Only text", "value": "*.txt"},
                {"name": "All Files", "value": "*"},
            ],
        }))
        document = root / "example.txt"
        document.write_text("before sample\nalpha sample\nbeta sample\n")
        (root / "alpha.cpp").write_text("alpha in source\n")
        nested = root / "nested"
        nested.mkdir()
        (nested / "nested.txt").write_text("alpha in nested folder\n")
        environment = dict(os.environ, HOME=directory, TERM="xterm-256color",
                           TEXTLT_TERMINAL_CLIPBOARD="1",
                           XDG_CONFIG_HOME=str(config.parent), XDG_DATA_HOME=str(root / "data"),
                           XDG_CACHE_HOME=str(root / "cache"), XDG_STATE_HOME=str(root / "state"))

        with Terminal(binary, root, [], environment) as term:
            open_search(term)

            # Options is first, while Search opens with keyboard focus in the query.
            options = term.position("  Options  ")
            assert options[0] < term.position("  Search  ")[0]
            term.click_at(options)
            term.click("Choose Mask")
            term.wait_for("Back to Options")
            term.click("Only text")
            term.send("\r")
            term.wait_for("Applied filter: Only text")

            x, y = term.position("Before ")
            term.click_at((x + len("Before "), y))
            term.send("1")
            point = term.position("[x] nested")
            click = mouse(0, point) + mouse(0, point, "m")
            term.send(click * 2)
            term.wait_for("[ ] nested")

            term.click("  Search  ")
            term.send("alpha\r")
            term.wait_for("Contents · alpha")
            term.wait_for("1 match · 1 file")
            term.wait_for("before sample")
            replace_query(term, "alpha", "beta")
            term.wait_for("Contents · beta")
            term.position("example.txt:3:1")

            # The mode toggle and recent-search recall both feed Enter in the query.
            term.click("Contents ⇄")
            term.click("  Clear  ")
            term.send("example\r")
            term.wait_for("Filenames · example")
            term.click("History")
            term.wait_for("Recent searches")
            term.send(f"{ESC}[B\r")
            term.wait_for("Filenames · example")
            assert "Recent searches" not in "\n".join(term.rows)
            term.send("\r")
            term.wait_for("Contents · beta")

            # Maximize and restore preserve results and use the resized viewport.
            restored_x, restored_y = term.position("Search in Files")
            term.click("Maximize")
            max_x, max_y = term.wait_for("Search in Files")
            assert max_x < restored_x and max_y < restored_y
            term.wait_for("Restore")
            term.wait_for("Contents · beta")
            control_x, control_y = resize(term, 56, 19, "Restore")
            assert control_x < 56 and control_y == 1
            term.position("Contents · beta")
            resize(term, pty_test.WIDTH, pty_test.HEIGHT, "Restore")
            term.send(F11)
            assert term.wait_for("Search in Files") == (restored_x, restored_y)
            term.wait_for("Maximize")
            term.position("example.txt:3:1")

            # New searches evict the oldest entries, including zero-match searches.
            previous = "beta"
            for index in range(10):
                query = f"missing-{index}"
                replace_query(term, previous, query)
                previous = query
            term.wait_for("No matches.")
            replace_query(term, previous, "missing-0")
            term.click("History")
            heading = term.wait_for("Recent searches")
            assert "missing-0" in term.rows[heading[1]]
            history_rows = [row for row in term.rows[heading[1]:] if "Contents  missing-" in row]
            assert len(history_rows) == 10, term.rows
            assert not any("Contents  beta" in row for row in term.rows[heading[1]:]), term.rows
            term.click("Contents  missing-1")
            term.wait_for("Contents · missing-0")
            replace_query(term, "missing-1", "beta")
            term.wait_for("Contents · beta")

            copied = term.send("\t" * 8 + "\r")
            assert b"\x1b]52;c;" + base64.b64encode(b"beta sample") in copied
            term.wait_for("Copied matching line.")
            copied = term.click("Copy Paths")
            assert b"\x1b]52;c;" + base64.b64encode(os.fsencode(document)) in copied
            term.wait_for("Copied 1 path(s).")

            term.click("example.txt:3:1")
            term.send("\r")
            term.wait_for("beta sample")
            assert "Search in Files" not in "\n".join(term.rows), term.rows
            open_search(term, "Contents · beta")
            term.click("History")
            term.wait_for("Contents  missing-2")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
