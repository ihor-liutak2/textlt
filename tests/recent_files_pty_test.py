import json
import os
from pathlib import Path
import sys
import tempfile

from editor_context_menu_pty_test import ESC, Terminal, mouse, wait_for_dialog_close


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-recent-files-") as directory:
        root = Path(directory).resolve()
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text('{"show_file_explorer":false}')

        primary_folder = root / "primary"
        archive_folder = root / "archive"
        for folder in (primary_folder, archive_folder):
            folder.mkdir()
        files = []
        for index in range(24):
            folder = primary_folder if index < 20 else archive_folder
            path = folder / f"recent-{index:02}.txt"
            path.write_text(f"Document body {index:02}\n")
            files.append({"path": str(path)})
        (config / "document_files.json").write_text(json.dumps({"recent_files": files}))
        env = dict(os.environ, HOME=directory, TERM="xterm-256color",
                   XDG_CONFIG_HOME=str(config.parent), XDG_DATA_HOME=str(root / "data"),
                   XDG_CACHE_HOME=str(root / "cache"), XDG_STATE_HOME=str(root / "state"))

        with Terminal(binary, root, [], env) as term:
            term.click("File")
            term.click_at(term.wait_for("Recent Files"))
            term.wait_for("› recent-00.txt")
            assert not any("recent-23.txt" in row for row in term.rows), term.rows

            term.send(f"{ESC}[B" * 23)
            x, y = term.wait_for("› recent-23.txt")
            term.send(mouse(64, (x, y)))
            term.wait_for("› recent-22.txt")

            # The entire row is interactive, including space beyond the name.
            x, y = term.position("recent-23.txt")
            term.click_at((x + 25, y))
            term.wait_for("› recent-23.txt")
            term.click(" Open ")
            wait_for_dialog_close(term, "› recent-23.txt")
            term.wait_for("Document body 23")
            assert not any("Recent Files" in row for row in term.rows), term.rows


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
