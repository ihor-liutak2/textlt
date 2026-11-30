import os
from pathlib import Path
import subprocess
import sys
import tempfile

from editor_context_menu_pty_test import ESC, Terminal


def open_stash(term):
    term.click("Tools")
    term.click_at(term.wait_for("Git..."))
    term.wait_for("Branches")
    assert any("Branches" in row and row.index("Branches") < row.index("Stash")
               < row.index("Server") for row in term.rows if "Stash" in row and "Server" in row)
    term.click(" Stash ")
    term.wait_for("Restore staged state")
    _, footer_row = term.wait_for("Copy output")
    assert footer_row > term.position("Changed files")[1]
    assert all(action in term.rows[footer_row - 1]
               for action in ("New", "Apply", "Pop", "Drop", "Diff", "Refresh"))


def create(term, message):
    term.click(" New ")
    term.wait_for("[x] Include untracked files")
    term.send(message)
    # Earlier stash notifications can cover this button until they expire.
    term.click_at(term.wait_for(" Create "))
    term.wait_for("Stash created.")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-stash-ui-") as directory:
        root = Path(directory).resolve()
        repo = root / "repo"
        repo.mkdir()
        tracked = repo / "tracked.txt"
        untracked = repo / "untracked-stash-file.txt"
        config = root / "config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text('{"show_file_explorer":false}')
        env = dict(os.environ, HOME=str(root), XDG_CONFIG_HOME=str(config.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_STATE_HOME=str(root / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=str(root / "git-config"))
        for key in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR",
                    "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
                    "GIT_CONFIG_COUNT", "GIT_CONFIG_PARAMETERS", "GIT_TEMPLATE_DIR"):
            env.pop(key, None)

        def git(*args):
            return subprocess.check_output(["git", *args], cwd=repo, env=env, text=True)

        git("init", "-q")
        git("symbolic-ref", "HEAD", "refs/heads/stash-ui")
        git("config", "user.name", "Stash UI Test")
        git("config", "user.email", "stash@example.invalid")
        tracked.write_text("baseline line")
        git("add", tracked.name)
        git("commit", "-qm", "baseline")
        tracked.write_text("changed working line")
        untracked.write_text("untracked line\n")

        with Terminal(binary, repo, tracked, env) as term:
            term.wait_for("changed working line")
            open_stash(term)
            term.click(" Copy output ")
            term.wait_for("No stash command output to copy.")
            term.click(" New ")
            term.wait_for("[x] Include untracked files")
            term.position("[ ] Keep staged changes")
            if any("[ ] Staged changes only" in row for row in term.rows):
                term.click("Staged changes only")
                term.wait_for("[x] Staged changes only")
                term.position("[ ] Include untracked files")
                term.click("Keep staged changes")
                term.wait_for("[x] Keep staged changes")
                term.position("[ ] Staged changes only")
            term.send(ESC)
            term.wait_for("No stashes.")
            assert not git("stash", "list")

            create(term, "editor stash")
            term.wait_for("Git: Stash created.")
            term.position(" Refresh ")  # The live notification must not cover the footer.
            term.wait_for("[stash-ui]  editor stash")
            term.wait_for(untracked.name)
            assert not untracked.exists() and tracked.read_text() == "baseline line"

            external = repo / "other-untracked.txt"
            external.write_text("belongs to the newer stash\n")
            git("stash", "push", "-u", "-m", "external stash")
            # The success notification can briefly cover the right side of the footer.
            term.click_at(term.wait_for(" Refresh "))
            term.wait_for("external stash")
            term.wait_for(untracked.name)  # Refresh keeps the selected hash despite the shifted ref.
            assert not any(external.name in row for row in term.rows)
            git("stash", "drop", "stash@{0}")
            term.click(" Refresh ")

            term.send(ESC)
            term.wait_for("baseline line")

            term.click("baseline line")
            term.send("unsaved-")
            term.wait_for("unsaved-baseline line")
            open_stash(term)
            term.click(" Apply ")
            term.wait_for("Save unsaved changes before using stash")
            assert tracked.read_text() == "baseline line" and not untracked.exists()
            term.send(ESC)
            term.wait_for("unsaved-baseline line")
            term.send("\x1a")  # Ctrl+Z: undo the edit, not the underlying Git change.
            term.wait_for("baseline line")
            term.send("\x13")  # Undo changes the text; Save clears the dirty flag.
            assert tracked.read_text() == "baseline line", repr(tracked.read_text())

            open_stash(term)
            term.click(" Apply ")
            term.wait_for("Stash applied.")
            assert untracked.exists() and len(git("stash", "list").splitlines()) == 1
            term.send(ESC)
            term.wait_for("changed working line")

            open_stash(term)
            git("add", tracked.name)
            create(term, "pop me")
            term.click("pop me")
            term.click("Restore staged state")
            term.wait_for("[x] Restore staged state")
            term.click(" Pop ")
            term.wait_for("Stash restored and removed.")
            assert untracked.exists() and "editor stash" in git("stash", "list")
            assert tracked.name in git("diff", "--cached", "--name-only")
            term.click(" Drop ")
            term.wait_for("Permanently remove stash@{0}")
            term.send(ESC)
            assert "editor stash" in git("stash", "list")
            term.click(" Drop ")
            term.wait_for("Permanently remove stash@{0}")
            term.wait_for("Type drop to confirm:")
            term.send("drop")
            term.click(" Confirm ")
            term.wait_for("Stash deleted.")
            assert not git("stash", "list")

            create(term, "show patch")
            # There is also a Diff tab; click the button in the stash footer.
            term.click_at(next((row.index("Diff", row.index("Drop")) + 1, y)
                               for y, row in enumerate(term.rows, 1) if "Drop" in row and "Diff" in row))
            term.wait_for("+changed working line")
            term.wait_for("+untracked line")
            term.wait_for("[RO]")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
