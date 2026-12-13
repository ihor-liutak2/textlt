import os
from pathlib import Path
import sys
import tempfile

from editor_context_menu_pty_test import Terminal, wait_for_dialog_close


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-actions-sidebar-") as directory:
        root = Path(directory)
        project = root / "Project with a long sidebar name"
        project.mkdir()
        config = root / "config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text(
            '{"show_file_explorer":true,"show_actions_sidebar":true}'
        )
        env = dict(os.environ, HOME=directory, XDG_CONFIG_HOME=str(config.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_STATE_HOME=str(root / "state"), TERM="xterm-256color",
                   TEXTLT_INITIAL_WORKSPACE=str(project))

        with Terminal(binary, project, [], env) as term:
            assert all(" Proj " not in row for row in term.rows), term.rows
            term.click("Project:")
            term.wait_for("Add Project")
            term.position(project.name)
            term.position("Rename")
            term.position("Remove")
            term.position("Set Connection")
            term.position("Remote Files")
            term.click("Add Current")
            wait_for_dialog_close(term, "Add Project")
            term.wait_for("Project:")

            term.click("Project:")
            term.wait_for("Add Project")
            term.send("\x1b")
            wait_for_dialog_close(term, "Add Project")

            term.click("Actions")
            term.wait_for("Groups / Pages")

            group_x, group_y = term.wait_for(project.name)
            assert group_x > 0 and group_y >= 1

            term.click("Text    Notes")
            assert all(" Projects:" not in row for row in term.rows), term.rows


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
