import os
from pathlib import Path
import sys
import tempfile

from editor_context_menu_pty_test import Terminal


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
            projects_tab = term.wait_for(" Proj ")
            term.click("Actions")
            term.wait_for("Groups / Pages")

            # The Actions group overlaps the old Documents sidebar tab.
            group_x, group_y = term.wait_for(project.name)
            tab_x, tab_y = projects_tab
            assert group_y == tab_y and group_x <= tab_x < group_x + len(project.name)
            term.click_at(projects_tab)
            term.position("Groups / Pages")
            term.position(project.name)

            term.click("Text    Notes")
            term.click_at(term.wait_for(" Proj "))
            term.wait_for(" Projects:")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
