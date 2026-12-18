import argparse
import base64
import errno
import fcntl
import os
from pathlib import Path
import pty
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unicodedata

from pty_session import start_pty, terminate_process


ESC = "\x1b"
WIDTH, HEIGHT = 128, 36
ANSI = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]|\x1b[P\]][^\x07\x1b]*(?:\x07|\x1b\\)"
                 rb"|\x1b[()][0-9A-Za-z]|\x1b.")


def mouse(button, point, suffix="M"):
    x, y = point
    return f"{ESC}[<{button};{x};{y}{suffix}"


def wait_for_dialog_close(term, marker):
    return term.wait_for_screen(
        f"dialog containing {marker!r} to close",
        lambda rows: all(marker not in row for row in rows),
    )


def click_and_close(term, button, marker):
    output = term.click(button)
    return output + wait_for_dialog_close(term, marker)


class Terminal:
    def __init__(self, binary, root, path, environment, *, trace=False):
        self.rows = []
        self.pending_output = b""
        self.raw_frame = b""
        self.frame_number = 0
        self.trace = trace
        self.started = time.monotonic()
        paths = path if isinstance(path, (list, tuple)) else [path]
        self.process, self.fd = start_pty([binary, *map(str, paths)], root, environment, WIDTH, HEIGHT)
        self.log(f"started pid={self.process.pid}, terminal={WIDTH}x{HEIGHT}, "
                 f"platform={sys.platform}, Python={sys.version.split()[0]}, "
                 f"Unicode={unicodedata.unidata_version}")
        try:
            self.read(timeout=5, settle=0.8)
        except BaseException:
            self.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def log(self, message):
        if self.trace:
            print(f"[PTY +{time.monotonic() - self.started:.3f}s] {message}", flush=True)

    def close(self):
        if self.fd is None:
            return
        fd, self.fd = self.fd, None
        try:
            os.close(fd)
        finally:
            terminate_process(self.process)

    def read(self, timeout=2, settle=0.12):
        chunks = []
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            wait = min(settle, deadline - time.monotonic()) if chunks else deadline - time.monotonic()
            if not select.select([self.fd], [], [], max(0, wait))[0]:
                break
            try:
                chunk = os.read(self.fd, 65536)
            except OSError as error:
                # PTY masters report EIO on Linux/macOS after the slave closes.
                if error.errno == errno.EIO:
                    break
                raise
            if not chunk:
                break
            chunks.append(chunk)
        if chunks:
            output = b"".join(chunks)
            # FTXUI ends each terminal flush with NUL. A PTY read can contain
            # several flushes or stop in the middle of a frame or UTF-8 glyph.
            *flushes, self.pending_output = (self.pending_output + output).split(b"\x00")
            self.log(f"read {len(output)} bytes in {len(chunks)} chunks, "
                     f"{len(flushes)} complete flushes, {len(self.pending_output)} bytes pending")
            for flush in flushes:
                plain = ANSI.sub(b"", flush).decode("utf-8")
                rows = [row for row in re.split(r"[\r\n]+", plain) if row]
                if len(rows) < HEIGHT:
                    self.log(f"flush had {len(rows)} rows; screen unchanged")
                    continue
                self.raw_frame = flush
                self.rows = rows[-HEIGHT:]
                self.frame_number += 1
                if self.trace:
                    numbered = "\n".join(f"{y:2d} {row.rstrip()}" for y, row in enumerate(self.rows, 1))
                    self.log(f"frame {self.frame_number} ({len(rows)} rows)\n{numbered}")
            return output
        if self.trace:
            self.log(f"read returned no output (process status={self.process.poll()})")
        return b""

    def send(self, payload):
        self.log(f"send {payload!r}")
        os.write(self.fd, payload.encode())
        return self.read()

    def position(self, text):
        for row_number, row in enumerate(self.rows, 1):
            if text in row:
                prefix = row[:row.index(text)]
                columns = sum(2 if unicodedata.east_asian_width(char) in ("W", "F") else 1
                              for char in prefix if not unicodedata.combining(char))
                self.log(f"found {text!r} at ({columns + 1}, {row_number})")
                return columns + 1, row_number
        raise AssertionError(f"Missing {text!r}:\n" + "\n".join(self.rows))

    def click(self, text):
        return self.click_at(self.position(text))

    def wait_for(self, text, timeout=5):
        self.wait_for_screen(repr(text), lambda rows: any(text in row for row in rows), timeout)
        return self.position(text)

    def wait_for_screen(self, description, matches, timeout=5):
        self.log(f"wait up to {timeout}s for {description}")
        deadline = time.monotonic() + timeout
        output = bytearray()
        while not matches(self.rows):
            remaining = deadline - time.monotonic()
            status = self.process.poll()
            if remaining <= 0 or status is not None:
                raise AssertionError(f"Waiting for {description} (frame {self.frame_number}, "
                                     f"{len(self.pending_output)} bytes pending, process status={status}):\n"
                                     + "\n".join(self.rows))
            output.extend(self.read(timeout=remaining))
        return bytes(output)

    def click_at(self, point, button=0):
        return self.send(mouse(button, point) + mouse(button, point, "m"))

    def drag(self, start, end):
        self.send(mouse(0, start) + mouse(32, end) + mouse(0, end, "m"))

    def open_menu(self, point):
        self.click_at(point, button=2)
        self.position("Copy File Path")

    def require_closed(self):
        assert all("Copy File Path" not in row for row in self.rows), self.rows


def test_editing(term, path, clipboard):
    x, y = term.position("left aBc right")
    term.click_at((x, 1), button=2)
    term.require_closed()

    term.drag((x + 5, y), (x + 8, y))
    term.open_menu((x + 13, y))
    term.click("Toggle Case")
    term.position("left AbC right")
    term.require_closed()
    term.open_menu((x + 13, y))
    term.send("\r")  # Undo is the first available item.
    term.position("left aBc right")
    term.open_menu((x + 13, y))
    term.send("\r")  # Redo is now the first available item.
    term.position("left AbC right")

    term.drag((x + 5, y), (x + 8, y))
    term.open_menu((x + 13, y))
    term.click("UPPERCASE")
    term.position("left ABC right")
    term.open_menu((x + 13, y))
    term.click("lowercase")
    term.position("left abc right")
    term.open_menu((x + 13, y))
    term.click(" Copy ")
    assert clipboard.read_text() == "abc", repr(clipboard.read_text())
    term.open_menu((x + 13, y))
    term.click(" Cut ")
    assert clipboard.read_text() == "abc", repr(clipboard.read_text())
    term.position("left  right")
    term.open_menu((x + 13, y))
    term.click(" Paste ")
    term.position("left abc right")

    term.open_menu((x + 13, y))
    term.click("Copy File Path")
    assert clipboard.read_text() == str(path)
    term.position("Path copied.")
    # The toast must expire while the terminal is idle; no keypress should be
    # required to make the normal editor row visible again.
    term.read(timeout=1.1)
    term.position("Path copied.")
    term.read(timeout=3, settle=0.2)
    assert all("Path copied." not in row for row in term.rows), term.rows
    term.drag((x, y), (x + 4, y + 1))
    term.open_menu((x + 20, y))
    term.click("Indent Right")
    assert "  left abc right" in term.rows[y - 1]
    assert "  second" in term.rows[y]
    term.open_menu((x + 20, y))
    term.click("Indent Left")
    assert "  left abc right" not in term.rows[y - 1]
    assert "  second" not in term.rows[y]

    term.drag((x + 5, y), (x + 8, y))
    term.open_menu((x + 13, y))
    term.click("Find Selection")
    term.position("1 match")
    term.send(ESC)
    x, y = term.position("left abc right")
    term.open_menu((WIDTH - 4, HEIGHT - 3))
    term.send(ESC)
    term.require_closed()
    term.open_menu((x + 20, y))
    term.click_at((x, y))
    term.require_closed()


def open_compare(term):
    term.click("Tools")
    term.click_at(term.wait_for("Git..."))
    # Opening the Git modal refreshes repository status before its first frame.
    term.click_at(term.wait_for("Compare"))
    term.click_at(term.wait_for("Open side by side"))
    term.wait_for("[RO]")
    # The new pane needs a repaint after its first layout pass.
    term.send(mouse(35, (1, 1)))


def test_read_only(term, clipboard):
    open_compare(term)
    x, y = term.position("left aBc right")
    term.drag((x + 5, y), (x + 8, y))
    term.click("old line")
    term.open_menu((x + 13, y))
    for label in (" Cut ", " Paste ", "Toggle Case", "Indent Right", "Copy File Path"):
        term.click(label)
        term.position("Copy File Path")
    term.click(" Copy ")
    assert clipboard.read_text() == "aBc"
    term.position("left aBc right")
    term.require_closed()


def require_compare_closed(term):
    term.wait_for("| Plain Text")
    frame = "\n".join(term.rows)
    assert "[RO]" not in frame and "↑ Prev" not in frame and "↓ Next" not in frame, frame
    term.position("left abc right")


def test_compare_exit(term):
    term.click("Options")
    term.click_at(term.wait_for("View Layout..."))
    term.click_at(term.wait_for("Three columns"))
    term.wait_for("Set pane 3")
    term.send(ESC)
    require_compare_closed(term)
    term.position("3: sample.txt")

    open_compare(term)
    term.click("File")
    term.click_at(term.wait_for("Close Git Compare"))
    require_compare_closed(term)
    term.position("3: sample.txt")

    open_compare(term)
    term.click("File")
    term.click_at(term.wait_for("Recent Files"))
    term.wait_for("Enter or double-click opens selected file")
    term.send("\r")
    require_compare_closed(term)
    term.position("3: sample.txt")

    open_compare(term)
    term.click("Options")
    term.click_at(term.wait_for("View Layout..."))
    term.click_at(term.wait_for(" Single "))
    term.send(ESC)
    require_compare_closed(term)
    assert "2: sample.txt" not in "\n".join(term.rows), term.rows


def test_terminal_clipboard(term):
    x, y = term.position("left aBc right")
    term.click_at((x + 5, y))
    term.open_menu((x + 13, y))
    output = term.click(" Paste ")
    assert b"\x1b]52;c;?\x1b\\" in output, "Paste did not query the terminal clipboard"
    encoded = base64.b64encode(b"terminal-").decode("ascii")
    term.send(f"{ESC}]52;c;{encoded}{ESC}\\")
    line = "left terminal-aBc right"
    x, y = term.position(line)
    term.click_at((x, y))
    output = term.send("\x03")  # Ctrl+C
    encoded = base64.b64encode(line.encode()).decode()
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "Copy without a selection did not send the current line"

    term.drag((x + 14, y), (x + 17, y))
    output = term.send("\x03")
    encoded = base64.b64encode(b"aBc").decode()
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "Copy with a selection did not send the selected text"

    term.drag((x + 14, y), (x + 17, y))
    output = term.send("\x18")  # Ctrl+X
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "Cut with a selection did not send the selected text"
    term.position("left terminal- right")
    term.send("\x1a")
    term.position(line)

    term.click_at((x, y))
    output = term.send("\x18")
    encoded = base64.b64encode(line.encode()).decode()
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "Cut without a selection did not send the current line"
    term.send("\x1a")
    term.position(line)


def test_osc52_multiline_utf8(term):
    x, y = term.position("éΣ")
    term.drag((x, y), (x + 6, y + 1))
    output = term.send("\x03")  # Ctrl+C
    encoded = base64.b64encode("éΣ\nsecond".encode()).decode()
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "OSC 52 did not preserve UTF-8 multiline selection"

    term.drag((x, y), (x + 6, y + 1))
    output = term.send("\x18")  # Ctrl+X
    assert f"{ESC}]52;c;{encoded}{ESC}\\".encode() in output, \
        "Cut did not transmit UTF-8 multiline selection"
    term.position("third")
    term.send("\x1a")
    term.position("second")


def test_failed_native_write(term):
    x, y = term.position("left aBc right")
    term.drag((x + 5, y), (x + 8, y))
    term.send("\x18")  # Ctrl+X
    term.position("left aBc right")


def test_failed_osc52_falls_back(binary, path, environment, clipboard):
    input_master, input_slave = pty.openpty()
    output_master, output_slave = pty.openpty()
    window_size = struct.pack("HHHH", HEIGHT, WIDTH, 0, 0)
    fcntl.ioctl(input_slave, termios.TIOCSWINSZ, window_size)
    fcntl.ioctl(output_slave, termios.TIOCSWINSZ, window_size)
    process = None
    try:
        process = subprocess.Popen(
            [binary, str(path)], stdin=input_slave, stdout=output_slave,
            stderr=subprocess.DEVNULL, env=environment)
        os.close(input_slave)
        input_slave = None
        os.close(output_slave)
        output_slave = None

        # Let startup output reach the PTY before disabling the output path.
        # Keeping stdin on its own PTY allows the test to trigger Cut after
        # stdout fails, which exercises native clipboard fallback.
        deadline = time.monotonic() + 5
        last_output = None
        received_output = False
        while time.monotonic() < deadline:
            if process.poll() is not None:
                raise AssertionError("TextLT exited before PTY output was disabled")
            readable, _, _ = select.select([output_master], [], [], 0.1)
            if readable:
                try:
                    data = os.read(output_master, 65536)
                except OSError as error:
                    if error.errno == errno.EIO:
                        break
                    raise
                if not data:
                    break
                received_output = True
                last_output = time.monotonic()
            elif received_output and time.monotonic() - last_output >= 0.5:
                break
        assert received_output, "TextLT did not initialize its output PTY"

        os.close(output_master)
        output_master = None
        clipboard.unlink(missing_ok=True)
        os.write(input_master, b"\x18")  # Cut the current line.
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline and not clipboard.exists():
            if process.poll() is not None:
                raise AssertionError("TextLT exited before native clipboard fallback")
            time.sleep(0.05)
        assert clipboard.exists(), "Failed OSC 52 transmission did not fall back to native clipboard"
        assert clipboard.read_text() == "left aBc right", \
            "Native fallback received incorrect current-line content"
    finally:
        for fd in (input_master, input_slave, output_master, output_slave):
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    pass
        if process is not None:
            terminate_process(process)


def test_git_commit_paste(term, clipboard):
    term.click("Tools")
    git_item = term.wait_for("Git...")
    term.click_at((git_item[0] + 3, git_item[1]))
    term.wait_for(" Branches ")

    # Single-line Git popup inputs use the same double-click selection.
    term.click(" Branches ")
    term.click(" New ")
    term.wait_for("Branch name:")
    term.send("draft-branch")
    draft = term.wait_for("draft-branch")
    term.click_at(draft)
    term.click_at(draft)
    term.send("new-name")
    _, branch_y = term.wait_for("new-name")
    assert term.rows[branch_y - 1].split("Branch name:", 1)[1].strip(" │") == "new-name", term.rows
    term.send(ESC)

    term.click_at(term.wait_for(" Commit "))
    term.wait_for("Files to commit:")
    term.wait_for("Commit message:")

    # Pasting right after opening the tab must target the message, not the staged list.
    clipboard.write_bytes(b"Commit subject\r\n\r\nClipboard body")
    term.send("\x16")  # Ctrl+V
    term.wait_for("Commit subject")
    term.wait_for("Clipboard body")

    # Clicking the staged list should not append to the unfocused draft.
    term.click_at(term.wait_for("[x] sample.txt"))
    clipboard.write_text("Wrong target")
    term.send("\x16")
    assert not any("Wrong target" in row for row in term.rows)

    # Clicking an unused row in the message area should focus it again.
    x, y = term.position("Commit message:")
    term.click_at((x + 20, y + 5))
    term.send(f"{ESC}[200~\r\nTerminal body{ESC}[201~")
    term.wait_for("Terminal body")
    term.wait_for("Clipboard body")

    # Double-clicking an existing line selects the full multiline draft.
    term.click_at(term.wait_for("[x] sample.txt"))
    message = term.wait_for("Commit subject")
    term.click_at(message)
    term.click_at(message)
    clipboard.write_bytes(b"Replacement subject\r\n\r\nReplacement body")
    term.send("\x16")
    term.wait_for("Replacement body")
    assert not any(old in row for old in ("Commit subject", "Clipboard body", "Terminal body")
                   for row in term.rows), term.rows

    # The Commit tab and footer button share a label. Use the one below the input.
    _, message_y = term.position("Commit message:")
    commit_button = next((row.index(" Commit ") + 2, y)
                         for y, row in enumerate(term.rows, 1)
                         if y > message_y and " Commit " in row)
    term.click_at(commit_button)
    term.wait_for("Confirm commit")
    term.click(" Cancel ")
    term.wait_for("Git action cancelled.")
    assert not any("Git: " in row for row in term.rows)
    term.click_at(commit_button)
    term.wait_for("Confirm commit")
    term.send("\r")
    term.wait_for("Git: Commit completed.")
    term.position("Copy output")

    # No remote is configured: this fails locally and leaves diagnostics in Git.
    term.click(" Server ")
    term.click(" Push ")
    term.wait_for("Confirm push")
    term.send("\r")
    _, toast_y = term.wait_for("Git: Push failed.")
    assert "No configured push destination" not in term.rows[toast_y - 1]
    term.wait_for("No configured push destination")


SCENARIOS = (
    "editing",
    "read_only",
    "compare_exit",
    "git_commit_paste",
    "terminal_clipboard",
    "osc52_multiline_utf8",
    "failed_native_write",
    "failed_osc52_fallback",
)


def run_scenario(binary, scenario):
    with tempfile.TemporaryDirectory(prefix=f"textlt-{scenario}-") as directory:
        root = Path(directory).resolve()
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "config.json").write_text('{"tab_size":2,"show_file_explorer":false}')
        path = root / "sample.txt"
        clipboard = root / "clipboard"
        tools = root / "bin"
        tools.mkdir()
        helper = tools / "xclip"
        helper.write_text('#!/bin/sh\ncase "$3" in\n -i) cat > "$TEXTLT_TEST_CLIPBOARD";;\n'
                          ' -o) cat "$TEXTLT_TEST_CLIPBOARD";;\nesac\n')
        helper.chmod(0o755)
        environment = dict(os.environ)
        # Never inherit the opt-in from a developer or CI shell. These tests
        # enable OSC 52 only through SSH markers in scenarios that need it.
        environment.pop("TEXTLT_TERMINAL_CLIPBOARD", None)
        environment.update(
            HOME=directory, TERM="xterm-256color", COLORTERM="truecolor",
            XDG_CONFIG_HOME=str(config.parent), XDG_DATA_HOME=str(root / "data"),
            XDG_CACHE_HOME=str(root / "cache"), XDG_STATE_HOME=str(root / "state"),
            PATH=f"{tools}:{os.defpath}", DISPLAY=":test",
            TEXTLT_TEST_CLIPBOARD=str(clipboard), GIT_CONFIG_NOSYSTEM="1",
            GIT_CONFIG_GLOBAL=str(root / "git-config"))
        for key in ("SSH_CONNECTION", "SSH_TTY", "SSH_CLIENT", "WSL_INTEROP", "WSL_DISTRO_NAME",
                    "XDG_SESSION_TYPE", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
            environment.pop(key, None)

        if scenario in {"read_only", "compare_exit", "git_commit_paste"}:
            git = shutil.which("git", path=environment["PATH"])
            if not git:
                raise RuntimeError(f"Git is required for the {scenario} PTY scenario")
            path.write_text("old line\nsecond\nthird\n")
            for args in (("init", "-q"), ("add", path.name),
                         ("-c", "user.name=Context Test", "-c", "user.email=test@example.invalid",
                          "commit", "-qm", "baseline")):
                subprocess.run([git, *args], cwd=root, env=environment, check=True)

        current_line = "left abc right" if scenario == "compare_exit" else "left aBc right"
        path.write_text(f"{current_line}\nsecond\nthird\n")
        if scenario == "git_commit_paste":
            for args in (("add", path.name), ("config", "user.name", "Context Test"),
                         ("config", "user.email", "test@example.invalid")):
                subprocess.run([git, *args], cwd=root, env=environment, check=True)
        binary = str(Path(binary).resolve())

        if scenario == "editing":
            with Terminal(binary, root, path, environment) as term:
                ordinary_frame = term.send(mouse(35, (1, 1)))
                assert b"left" in ANSI.sub(b"", ordinary_frame) and \
                    b"\x1b[48;2;40;92;135m" not in ordinary_frame
                test_editing(term, path, clipboard)
        elif scenario == "read_only":
            with Terminal(binary, root, path, environment) as term:
                test_read_only(term, clipboard)
        elif scenario == "compare_exit":
            with Terminal(binary, root, path, environment) as term:
                test_compare_exit(term)
        elif scenario == "git_commit_paste":
            with Terminal(binary, root, path, environment, trace=True) as term:
                test_git_commit_paste(term, clipboard)
            message = subprocess.check_output([git, "log", "-1", "--format=%B"], cwd=root,
                                              env=environment, text=True)
            assert message.strip() == "Replacement subject\n\nReplacement body", message
        elif scenario == "terminal_clipboard":
            with Terminal(binary, root, path, dict(environment, SSH_CONNECTION="fixture")) as term:
                test_terminal_clipboard(term)
        elif scenario == "osc52_multiline_utf8":
            unicode_path = root / "unicode.txt"
            unicode_path.write_text("éΣ\nsecond\nthird\n")
            with Terminal(binary, root, unicode_path,
                          dict(environment, SSH_CONNECTION="fixture")) as term:
                test_osc52_multiline_utf8(term)
        elif scenario == "failed_native_write":
            no_clipboard_environment = dict(environment)
            for key in ("DISPLAY", "SSH_CONNECTION", "SSH_TTY", "SSH_CLIENT", "WSL_INTEROP",
                        "WSL_DISTRO_NAME", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_SESSION_TYPE"):
                no_clipboard_environment.pop(key, None)
            with Terminal(binary, root, path, no_clipboard_environment) as term:
                test_failed_native_write(term)
        elif scenario == "failed_osc52_fallback":
            test_failed_osc52_falls_back(
                binary, path, dict(environment, SSH_CONNECTION="fixture"), clipboard)
        else:
            raise ValueError(f"Unknown PTY scenario: {scenario}")


def run(binary, scenario):
    started = time.monotonic()
    print(f"[{scenario}] starting (elapsed 0.00s)", flush=True)
    try:
        run_scenario(binary, scenario)
    except BaseException:
        elapsed = time.monotonic() - started
        print(f"[{scenario}] failed after {elapsed:.2f}s", flush=True)
        raise
    elapsed = time.monotonic() - started
    print(f"[{scenario}] passed in {elapsed:.2f}s", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=lambda value: str(Path(value).resolve()))
    parser.add_argument("--scenario", choices=SCENARIOS, required=True)
    args = parser.parse_args()
    run(args.binary, args.scenario)
