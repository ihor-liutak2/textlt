import json
import os
from pathlib import Path
import sys
import tempfile

from editor_context_menu_pty_test import WIDTH, Terminal, mouse
from open_files_bar_pty_test import resize


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-tree-") as directory:
        root = Path(directory)
        project = root / "project"
        nested = project / "alpha" / "beta"
        nested.mkdir(parents=True)
        (nested / "leaf.txt").write_text("nested file contents")
        (nested / "loop").symlink_to(project, target_is_directory=True)
        (project / "gamma").mkdir()
        config = root / ".config" / "textlt" / "config.json"
        config.parent.mkdir(parents=True)
        config.write_text('{"show_file_explorer":true}')
        env = dict(os.environ, HOME=directory, XDG_CONFIG_HOME=str(config.parent.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_STATE_HOME=str(root / "state"), TERM="xterm-256color",
                   TEXTLT_INITIAL_WORKSPACE=str(project))

        with Terminal(binary, project, [], env) as term:
            x, y = term.position(">[alpha]")
            assert term.rows[y - 1][30] == "┊", term.rows[y - 1]
            term.drag((31, y), (65, y))
            assert term.rows[y - 1][55] == "┊", term.rows[y - 1]
            assert json.loads(config.read_text())["sidebar_width"] == 53
            term.click(">[alpha]")
            assert term.position(">[beta]") == (x + 2, y + 1)
            term.click(">[beta]")
            term.position("leaf.txt")
            term.click(">[loop]")
            term.position("<cycle>")
            term.click(">[gamma]")
            term.position("↓[gamma]")
            term.click_at(term.position("leaf.txt"), button=2)
            for action in ("Copy Filename", "Copy Full Path", "Copy Relative Path"):
                term.position(action)
            term.position("Rename")
            term.send("\r")  # Copy the selected file.
            term.click("leaf.txt")
            term.send("\x7f")
            term.send("\r")
            term.position(">[beta]")
            assert all("leaf.txt" not in row for row in term.rows)
            term.click_at(term.position("↓[gamma]"), button=2)
            for action in ("Copy Filename", "Copy Full Path", "Copy Relative Path"):
                term.position(action)
            term.click("Paste")
            assert (project / "gamma" / "leaf.txt").read_text() == "nested file contents"
            term.position(">[beta]")
            term.position("leaf.txt")
            term.click("↓[alpha]")
            term.position(">[alpha]")
            term.position("↓[gamma]")

        with Terminal(binary, project, [], env) as term:
            _, y = term.position(">[alpha]")
            assert term.rows[y - 1][55] == "┊", term.rows[y - 1]
            resize(term, 80)
            assert term.rows[y - 1][37] == "┊", term.rows[y - 1]
            resize(term, WIDTH)
            assert term.rows[y - 1][55] == "┊", term.rows[y - 1]
            point = (56, y)
            term.send((mouse(0, point) + mouse(0, point, "m")) * 2)
            assert term.rows[y - 1][30] == "┊", term.rows[y - 1]
            assert json.loads(config.read_text())["sidebar_width"] == 28
            term.drag((31, y), (10, y))
            assert term.rows[y - 1][30] == "┊", term.rows[y - 1]
            point = term.position(">[alpha]")
            term.send((mouse(0, point) + mouse(0, point, "m")) * 2)
            term.position("↓[alpha]")
            term.click(">[beta]")
            point = term.position("leaf.txt")
            term.send((mouse(0, point) + mouse(0, point, "m")) * 2)
            term.wait_for("nested file contents")

        for index in range(60):
            (project / f"file-{index:02}.txt").touch()
        with Terminal(binary, project, [], env) as term:
            _, top = term.wait_for(">[alpha]")
            scrollbar = 29
            assert term.rows[top - 1][scrollbar - 1] == "┃"
            bottom = max(y for y, row in enumerate(term.rows, 1) if row[scrollbar - 1] == "│")
            term.drag((scrollbar, top), (scrollbar, bottom))
            term.wait_for("file-59.txt")
            assert term.rows[bottom - 1][scrollbar - 1] == "┃"
            term.click_at((scrollbar, top))
            term.wait_for(">[alpha]")
            term.send(mouse(65, (scrollbar, top)))
            term.wait_for_screen("wheel scrolls file list", lambda rows: all(">[alpha]" not in row for row in rows))


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
