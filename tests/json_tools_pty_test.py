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


def click_highlighted(terminal, label, expected):
    terminal.click(label)
    terminal.wait_for_screen(
        f"{label!r} highlighted with {expected!r}",
        lambda rows: expected in terminal.raw_frame,
    )
    return terminal.raw_frame


def open_tools(terminal):
    terminal.click("Options")
    terminal.click_at(terminal.wait_for("JSON Tools"))
    terminal.wait_for("Entire Document")


def run_position(terminal):
    x, y = terminal.wait_for("  Run  ")
    return x + 2, y


def assert_run_button(terminal, command):
    x, y = run_position(terminal)
    assert "─────────" in terminal.rows[y - 2], terminal.rows
    assert "─────────" in terminal.rows[y], terminal.rows
    terminal.wait_for_screen(
        f"{command!r} beside the Run button",
        lambda rows: len(rows) >= y and command in rows[y - 2][x + 4:],
    )
    assert not terminal.rows[y + 1][1:-1].strip(), terminal.rows
    return x, y


def assert_source_row(terminal):
    _, source_y = terminal.position("Source")
    _, close_y = terminal.position("Close")
    assert run_position(terminal)[1] < source_y < close_y, terminal.rows
    assert "[ Entire Document ] [ Selected Text ]" in terminal.rows[source_y - 1], terminal.rows


def run_command(terminal, label, with_mouse=False):
    _, button_y = run_position(terminal)
    for y, row in enumerate(terminal.rows[button_y + 1:], button_y + 2):
        # The editor's gutter remains visible in the one-column modal margin.
        command_row = row[1:]
        if command_row.lstrip().startswith(label + " "):
            terminal.click_at((len(command_row) - len(command_row.lstrip()) + 2, y))
            break
    else:
        raise AssertionError(f"Command {label!r} is missing:\n" + "\n".join(terminal.rows))
    if with_mouse:
        terminal.click_at(assert_run_button(terminal, label))
    else:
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
    frame = click_highlighted(terminal, "Search", b"\x1b[48;2;224;144;25m  Search  ")
    assert any(b"Find Key" in row.split(b"Original", 1)[0] and
               b"\x1b[48;2;43;37;32m \x1b[" in row.split(b"Original", 1)[0].split(b"Find Key", 1)[1]
               for row in frame.splitlines() if b"Original" in row), terminal.rows
    assert_source_row(terminal)
    paths_y = next(i for i, row in enumerate(terminal.rows) if row[1:30].strip() == "Paths")
    assert not terminal.rows[paths_y - 1][1:30].strip(), terminal.rows
    run_command(terminal, "Find Key", with_mouse=True)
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
    assert_source_row(terminal)
    click_highlighted(terminal, "Entire Document", b"\x1b[48;2;224;144;25m Entire Document ")
    click_highlighted(terminal, "Selected Text", b"\x1b[48;2;224;144;25m Selected Text ")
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
    run_point = assert_run_button(terminal, "Format")
    assert_source_row(terminal)
    for tab, command, hint in (
        ("Query Builder", "Run Query", "Set Collection for a nested array."),
        ("Search", "Find Key", "Run Find Key or Find Value."),
        ("Transform", "Flatten", "Choose a transformation, then Run."),
        ("Compare", "JSON Diff", "Choose a command, then Run to enter"),
        ("Statistics", "JSON Statistics", "Choose a report, then Run."),
        ("Document", "Format", "Choose a command, then Run."),
    ):
        frame = click_highlighted(terminal, tab, b"\x1b[48;2;3;102;214m  " + tab.encode() + b"  ")
        assert any(b"\x1b[48;2;246;248;250m \x1b[" in row.split(b"Original", 1)[0]
                   for row in frame.splitlines() if b"Original" in row), terminal.rows
        assert assert_run_button(terminal, command) == run_point, terminal.rows
        terminal.wait_for(hint)
    terminal.click("Statistics")
    run_command(terminal, "Element Count", with_mouse=True)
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
    run_command(terminal, "Run Query", with_mouse=True)
    terminal.wait_for("Query results staged.")
    resize(terminal, 68, 18)
    terminal.wait_for("[ Run ]")
    terminal.wait_for("Copy Result")
    terminal.click("Close")
    terminal.wait_for('{"z":[1,2],"a":true}')


def check_independent_scroll(terminal):
    open_tools(terminal)
    run_command(terminal, "Format")
    terminal.wait_for("Format completed.")
    original_x, original_y = terminal.position("Original")
    result_y = original_y
    result_x = terminal.rows[result_y - 1].index("Result") + 1
    assert original_x < result_x, terminal.rows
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
