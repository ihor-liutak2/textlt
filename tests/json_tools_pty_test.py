import fcntl
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import sys
import tempfile
import termios

import editor_context_menu_pty_test as pty


def open_tools(terminal):
    terminal.click("Options")
    terminal.click_at(terminal.wait_for("JSON Tools"))
    terminal.wait_for("Entire Document")


def run_command(terminal, label):
    terminal.click(label)
    terminal.send("\r")


def resize(terminal, width, height):
    pty.HEIGHT = height
    fcntl.ioctl(terminal.fd, termios.TIOCSWINSZ, struct.pack("HHHH", height, width, 0, 0))
    os.kill(terminal.process.pid, signal.SIGWINCH)
    terminal.send(pty.mouse(35, (1, 1)))


def check_full_flow(terminal):
    original = '{"z":[1,2],"a":true}'
    # Make an unsaved change before opening the modal.
    terminal.send(" ")
    open_tools(terminal)
    terminal.wait_for(original)
    run_command(terminal, "Format")
    terminal.wait_for('"z": [')
    terminal.click("Search")
    run_command(terminal, "Find Key")
    terminal.wait_for("Enter the exact object key")
    terminal.send("a\r")
    terminal.wait_for("1 match")
    terminal.wait_for('"/a"')
    run_command(terminal, "Navigate to Element")
    terminal.wait_for('Working element "/a"')
    terminal.wait_for("Working JSON")
    run_command(terminal, "Edit Element")
    terminal.wait_for("JSON Pointer")
    terminal.send("\t" + "\x7f" * 4 + "false\r")
    terminal.wait_for("Element updated in the working result.")
    terminal.wait_for('"a": false')
    terminal.click("Apply")
    terminal.wait_for('"a": false')
    terminal.send("\x1a")
    terminal.wait_for(original)
    terminal.send("\x19")
    terminal.wait_for('"a": false')

    terminal.send("\x01")
    open_tools(terminal)
    terminal.wait_for("Selected Text")
    run_command(terminal, "Minify")
    terminal.wait_for('{"z":[1,2],"a":false}')
    terminal.click("Open in New Tab")
    terminal.wait_for("Untitled")
    terminal.wait_for('{"z":[1,2],"a":false}')


def check_compact_layout(terminal):
    open_tools(terminal)
    resize(terminal, 68, 23)
    for label in ("Document", "Query Builder", "Search", "Transform",
                  "Compare", "Statistics", "Reset", "Copy Result", "Open in New Tab",
                  "Apply", "Close", "Original", "Result"):
        terminal.wait_for(label)
    terminal.click("Statistics")
    run_command(terminal, "Element Count")
    terminal.wait_for("JSON Pointer")
    terminal.send("/z\r")
    terminal.wait_for("Element Count completed.")
    terminal.click("Query Builder")
    run_command(terminal, "Set Collection")
    terminal.send("/z\r")
    terminal.wait_for('Collection "/z"')
    run_command(terminal, "Add Condition")
    terminal.send("\t" + "\x7f" + ">" + "\t" + "1\r")
    terminal.wait_for("(root) > 1")
    run_command(terminal, "Run Query")
    terminal.wait_for("Query results staged.")
    terminal.click("Close")
    terminal.wait_for('{"z":[1,2],"a":true}')


def check_independent_scroll(terminal):
    open_tools(terminal)
    run_command(terminal, "Format")
    terminal.wait_for("Format completed.")
    original_x, original_y = terminal.position("Original")
    result_x, result_y = terminal.position("Result")
    assert original_y == result_y and original_x < result_x, terminal.rows
    original = lambda: terminal.rows[original_y - 1][original_x - 1:result_x - 1]
    result = lambda: terminal.rows[result_y - 1][result_x - 1:]
    assert "1/67" in original() and "1/67" in result(), terminal.rows
    terminal.send(pty.mouse(65, (original_x + 2, original_y + 2)))
    assert "4/67" in original() and "1/67" in result(), terminal.rows
    terminal.click_at((result_x + 2, result_y + 2))
    terminal.send(pty.ESC + "[6~")
    assert "4/67" in original() and "1/67" not in result(), terminal.rows
    terminal.wait_for("Apply")
    terminal.wait_for("Close")


def run(binary):
    root_path = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="textlt-json-tools-") as directory:
        root = Path(directory)
        path = root / "example.json"
        path.write_text('{"z":[1,2],"a":true}\n', encoding="utf-8")
        long_path = root / "long.json"
        long_path.write_text("[\n" + ",\n".join(f" {i}" for i in range(65)) + "\n]\n", encoding="utf-8")
        scenarios = (
            ("Blueprint", check_full_flow, path),
            ("GitHub Light", check_compact_layout, path),
            ("Blueprint", check_independent_scroll, long_path),
        )
        for theme, scenario, document in scenarios:
            home = root / scenario.__name__
            config = home / ".config" / "textlt"
            themes = config / "themes"
            themes.mkdir(parents=True)
            for filename in ("blueprint.json", "github_light.json"):
                shutil.copyfile(root_path / "themes" / filename, themes / filename)
            (config / "config.json").write_text(json.dumps({
                "active_theme_name": theme,
                "show_file_explorer": False,
            }))
            env = dict(os.environ, HOME=str(home), TERM="xterm-256color", COLORTERM="truecolor",
                       TEXTLT_DATA_DIR=str(root_path), XDG_CONFIG_HOME=str(config.parent),
                       XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"),
                       XDG_STATE_HOME=str(home / "state"))
            pty.HEIGHT = 36
            with pty.Terminal(binary, root, document, env) as terminal:
                terminal.wait_for(f"Theme: {theme}")
                scenario(terminal)


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()))
