import os
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

import editor_context_menu_pty_test as terminal_fixture
from editor_context_menu_pty_test import ESC, Terminal, wait_for_dialog_close


F6 = ESC + "[17~"
F7 = ESC + "[18~"
F8 = ESC + "[19~"


def open_remote_files(term):
    term.click("Project")
    term.click_at(term.wait_for("Remote Files..."))
    term.wait_for("Set an active profile")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-remote-ui-") as directory:
        root = Path(directory).resolve()
        work = root / "work"
        work.mkdir()
        document = work / "document.txt"
        document.write_text("Remote Files test document\n")
        item = work / "remove-me.txt"
        item.write_text("removable\n")
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "remote_connections.json").write_text('{"connections": null}')
        env = dict(os.environ, HOME=str(root), XDG_CONFIG_HOME=str(config.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_STATE_HOME=str(root / "state"), TERM="xterm-256color",
                   COLORTERM="truecolor")

        with Terminal(binary, work, document, env) as term:
            term.wait_for("Remote Files test document")
            open_remote_files(term)
            term.wait_for("Could not load remote connections.")
            for removed in ("Active connection:", "Cached remote file: none", "Enter opens."):
                assert all(removed not in row for row in term.rows), term.rows

            # Opening confirmation from a row must also block the outer window close button.
            term.click(item.name)
            term.send(F8)
            term.wait_for("Confirm Delete")
            term.wait_for(item.name)
            term.wait_for("Delete")
            term.wait_for("Cancel")
            close_buttons = [(row.index("■") + 1, y)
                             for y, row in enumerate(term.rows, 1) if "■" in row]
            assert len(close_buttons) == 2, term.rows
            term.click_at(close_buttons[0])
            term.position("Confirm Delete")
            term.send(F6)
            term.position("Confirm Delete")
            term.click_at(close_buttons[1])
            wait_for_dialog_close(term, "Confirm Delete")
            assert item.exists()

            # Focus returns to the original pane and selection after cancellation.
            term.send(F8)
            term.wait_for("Confirm Delete")
            term.wait_for(item.name)
            assert item.exists()
            term.send(ESC)
            wait_for_dialog_close(term, "Confirm Delete")
            term.send(F8)
            term.wait_for("Confirm Delete")
            button_row = next(row for row in term.rows if "Delete" in row and "Cancel" in row)
            term.click_at((button_row.index("Delete") + 1, term.rows.index(button_row) + 1))
            wait_for_dialog_close(term, "Confirm Delete")
            term.wait_for("Deleted item.")
            assert not item.exists()

            term.send(F7)
            term.wait_for("Directory name")
            term.send("\r")
            wait_for_dialog_close(term, "Directory name")
            term.wait_for("Created directory.")
            assert (work / "New Folder").is_dir()

            term.click(" More ")
            term.wait_for("Last Error")
            term.click("Last Error")
            term.wait_for("Copy Error")
            term.send(ESC)
            wait_for_dialog_close(term, "Copy Error")
            term.position(" More ")
            term.send(ESC)
            wait_for_dialog_close(term, "╭Remote Files")
            assert all(" More " not in row for row in term.rows), term.rows

            open_remote_files(term)
            term.click(document.name)
            term.click(" Open ")
            wait_for_dialog_close(term, "╭Remote Files")
            term.wait_for("Remote Files test document")
            assert all("╭Remote Files" not in row for row in term.rows), term.rows

        with patch.multiple(terminal_fixture, WIDTH=180, HEIGHT=50):
            with Terminal(binary, work, document, env) as term:
                open_remote_files(term)
                _, title_y = term.position("╭Remote Files")
                title_row = term.rows[title_y - 1]
                origin = title_row.index("╭Remote Files")
                assert title_row.index("╮", origin) - origin + 1 == 168, title_row
                assert term.rows[title_y - 1 + 43][origin] == "╰", term.rows


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
