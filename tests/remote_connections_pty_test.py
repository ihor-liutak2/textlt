import json
import os
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

import editor_context_menu_pty_test as terminal_fixture
from editor_context_menu_pty_test import ESC, Terminal, wait_for_dialog_close


SECRET = "not-a-real-dropbox-secret"


def open_from_project_menu(term, label):
    term.click("Project")
    term.click_at(term.wait_for(label))
    return term.wait_for("╭Remote Connections")


def manage(term):
    return open_from_project_menu(term, "Manage Connections...")


def more(term, action):
    term.click_at(term.wait_for(" More "))
    term.click_at(term.wait_for(action))


def popup_action(term, label):
    point = next((row.index(label) + 1, y) for y, row in reversed(list(enumerate(term.rows, 1)))
                 if label in row)
    term.click_at(point)


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-connection-ui-") as directory:
        root = Path(directory).resolve()
        work = root / "work"
        work.mkdir()
        document = work / "document.txt"
        document.write_text("Remote Connections test document\n")
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        profiles = config / "remote_connections.json"
        profiles.write_text(json.dumps({
            "active_connection_id": "linked",
            "connections": [
                {"id": "linked", "name": "Project Profile", "type": "sftp", "ssh_config_host": "project-host"},
                {"id": "scratch", "name": "Sandbox Dropbox", "type": "dropbox", "app_secret": SECRET,
                 "token_file": str(root / "missing-token.json")},
            ],
        }))
        projects = config / "projects.json"
        projects.write_text(json.dumps({
            "active_project_id": "sample",
            "projects": [{"id": "sample", "name": "Example Project", "local_root": str(work),
                          "remote_connection_id": "linked"}],
        }))
        clipboard = root / "clipboard"
        tools = root / "bin"
        tools.mkdir()
        for command, script in {
            "xclip": 'case "$3" in -i) cat > "$TEXTLT_TEST_CLIPBOARD";; -o) cat "$TEXTLT_TEST_CLIPBOARD";; esac',
            "pbcopy": 'cat > "$TEXTLT_TEST_CLIPBOARD"',
            "pbpaste": 'cat "$TEXTLT_TEST_CLIPBOARD"',
        }.items():
            helper = tools / command
            helper.write_text("#!/bin/sh\n" + script + "\n")
            helper.chmod(0o755)
        env = dict(os.environ, HOME=str(root), XDG_CONFIG_HOME=str(config.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_CACHE_HOME=str(root / "cache"),
                   XDG_STATE_HOME=str(root / "state"), TERM="xterm-256color", COLORTERM="truecolor",
                   PATH=f"{tools}:{os.defpath}", DISPLAY=":test", TEXTLT_TEST_CLIPBOARD=str(clipboard))
        for key in ("TEXTLT_TERMINAL_CLIPBOARD", "SSH_CONNECTION", "SSH_TTY", "SSH_CLIENT",
                    "WSL_INTEROP", "WSL_DISTRO_NAME", "XDG_SESSION_TYPE", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
            env.pop(key, None)

        with Terminal(binary, work, document, env) as term:
            term.wait_for("Remote Connections test document")
            _, title_y = manage(term)
            title_row = term.rows[title_y - 1]
            assert title_row.index("╮") - title_row.index("╭") + 1 == 116
            term.position("Saved profiles")
            more(term, "Delete Profile")
            term.wait_for("Connection is used by")
            assert "linked" in profiles.read_text()

            term.click("Sandbox Dropbox")
            more(term, "Copy Profile")
            term.wait_for("[ ] Include secrets")
            term.click("Include secrets")
            term.wait_for("[X] Include secrets")
            term.send(ESC)
            wait_for_dialog_close(term, "Include secrets")
            more(term, "Copy Profile")
            term.wait_for("[ ] Include secrets")
            term.click(" Copy JSON ")
            wait_for_dialog_close(term, "Include secrets")
            term.wait_for("Copied profile without credentials.")
            shared = clipboard.read_text()
            assert "Sandbox Dropbox" in shared and SECRET not in shared, shared

            term.click(" Test ")
            term.wait_for("connection test failed.")
            more(term, "Last Test Result")
            term.wait_for("Copy Diagnostics")
            term.click(" Copy Diagnostics ")
            assert "Sandbox Dropbox: connection test failed." in clipboard.read_text()
            assert SECRET not in clipboard.read_text()
            term.send(ESC)
            wait_for_dialog_close(term, "Copy Diagnostics")

            term.click(" Edit ")
            term.wait_for("Edit Dropbox profile")
            assert all(SECRET not in row for row in term.rows)
            term.click(" Help ")
            term.wait_for("Dropbox Help")
            term.send(ESC)
            wait_for_dialog_close(term, "Dropbox Help")
            term.send(ESC)  # Clean editor returns to saved profiles without a prompt.
            wait_for_dialog_close(term, "Edit Dropbox profile")
            term.wait_for("Saved profiles")
            term.click(" Edit ")
            term.wait_for("Edit Dropbox profile")
            term.send(" draft")
            term.click(" Back ")
            term.wait_for("Unsaved Profile Changes")
            term.send(ESC)
            wait_for_dialog_close(term, "Unsaved Profile Changes")
            term.wait_for("Sandbox Dropbox draft")
            term.click(" Back ")
            term.wait_for("Unsaved Profile Changes")
            popup_action(term, " Discard ")
            wait_for_dialog_close(term, "Unsaved Profile Changes")
            term.wait_for("Saved profiles")
            assert "draft" not in profiles.read_text()

            # The diagnostics-copied notification can briefly cover the footer.
            term.click_at(term.wait_for(" Set Default "))
            term.wait_for("Default profile: Sandbox Dropbox")
            more(term, "Delete Profile")
            term.wait_for("Another saved profile will become the default.")
            closes = [(row.index("■") + 1, y) for y, row in enumerate(term.rows, 1) if "■" in row]
            assert len(closes) == 2, term.rows
            term.click_at(closes[0])
            term.position("Delete Sandbox Dropbox?")
            term.click_at(closes[1])
            wait_for_dialog_close(term, "Delete Sandbox Dropbox?")
            assert "scratch" in profiles.read_text()
            more(term, "Delete Profile")
            popup_action(term, " Delete Profile ")
            wait_for_dialog_close(term, "Delete Sandbox Dropbox?")
            term.wait_for("Deleted profile: Sandbox Dropbox")
            saved = json.loads(profiles.read_text())
            assert saved["active_connection_id"] == "linked"
            assert len(saved["connections"]) == 1

        with patch.multiple(terminal_fixture, WIDTH=72, HEIGHT=22):
            with Terminal(binary, work, document, env) as term:
                manage(term)
                term.click(" New Profile ")
                term.wait_for("Choose a provider.")
                term.click(" FTPS ")
                term.wait_for("New FTPS profile")
                assert term.position("Name")[1] < term.position("Host")[1]
                term.click(" Save ")
                term.wait_for("Enter the FTPS server host.")
                term.send("example.invalid")
                term.click(" Save ")
                term.wait_for("Saved profile: New FTPS")
                saved = json.loads(profiles.read_text())
                created = next(p for p in saved["connections"] if p["name"] == "New FTPS")
                assert created["host"] == "example.invalid"

                term.send(ESC)
                term.send(ESC)
                wait_for_dialog_close(term, "╭Remote Connections")
                open_from_project_menu(term, "Set/Change Connection...")
                term.wait_for("Assign a profile to Example Project")
                term.position("Currently linked: Project Profile")
                assert not any("Set Default" in row or " More " in row for row in term.rows)
                term.click("New FTPS")
                term.click("Assign to Project")
                wait_for_dialog_close(term, "╭Remote Connections")
                term.wait_for("Assigned New FTPS to Example Project.")
                assert json.loads(projects.read_text())["projects"][0]["remote_connection_id"] == created["id"]

                saved["connections"].extend(
                    {"id": f"extra-{i:02}", "name": f"Extra {i:02}", "type": "sftp",
                     "ssh_config_host": f"host-{i:02}"} for i in range(40))
                profiles.write_text(json.dumps(saved))
                manage(term)
                term.send((ESC + "[B") * 33)
                term.wait_for("> Extra 31")
                term.position("host-31")
                term.position(" More ")


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
