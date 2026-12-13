import errno
import fcntl
import json
import os
from pathlib import Path
import re
import select
import signal
import struct
import tempfile
import termios
import time

from pty_session import start_pty, terminate_process


ESC = "\x1b"
ANSI = re.compile(
    rb"\x1b\[[0-?]*[ -/]*[@-~]|\x1b[P\]][^\x07\x1b]*(?:\x07|\x1b\\)"
    rb"|\x1b[()][0-9A-Za-z]|\x1b."
)


class Terminal:
    def __init__(self, binary, root, environment, columns, rows):
        self.columns = columns
        self.height = rows
        self.rows = []
        self.process, self.fd = start_pty([binary], root, environment, columns, rows)
        try:
            self.wait_for("Options")
        except BaseException:
            self.close()
            raise

    def close(self):
        if self.fd is None:
            return
        fd, self.fd = self.fd, None
        try:
            os.close(fd)
        finally:
            terminate_process(self.process)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def read(self, timeout=2, settle=0.15):
        chunks = []
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            remaining = max(0, deadline - time.monotonic())
            if not select.select([self.fd], [], [], min(settle, remaining) if chunks else remaining)[0]:
                break
            try:
                chunk = os.read(self.fd, 65536)
            except OSError as error:
                if error.errno == errno.EIO:
                    break
                raise
            if not chunk:
                break
            chunks.append(chunk)
        if chunks:
            plain = ANSI.sub(b"", b"".join(chunks)).decode("utf-8", errors="replace")
            rows = [row for row in re.split(r"[\r\n]+", plain) if row]
            if len(rows) >= self.height:
                self.rows = rows[-self.height:]
        return b"".join(chunks)

    def send(self, payload):
        os.write(self.fd, payload.encode())
        return self.read()

    def position(self, label):
        for row_index, row in enumerate(self.rows, 1):
            if label in row:
                return row.index(label) + 1, row_index
        raise AssertionError(f"Missing {label!r}:\n" + "\n".join(self.rows))

    def wait_for(self, label, timeout=8):
        deadline = time.monotonic() + timeout
        while not any(label in row for row in self.rows):
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            self.read(timeout=remaining)
        return self.position(label)

    def click(self, label):
        x, y = self.position(label)
        self.click_at(x, y)

    def click_at(self, x, y):
        self.send(f"{ESC}[<0;{x};{y}M{ESC}[<0;{x};{y}m")

    def double_click(self, label):
        x, y = self.position(label)
        click = f"{ESC}[<0;{x};{y}M{ESC}[<0;{x};{y}m"
        self.send(click + click)

    def resize(self, columns, rows):
        self.columns = columns
        self.height = rows
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ,
                    struct.pack("HHHH", rows, columns, 0, 0))
        self.process.send_signal(signal.SIGWINCH)
        self.read(timeout=2)

    def wheel_down(self, x, y):
        self.send(f"{ESC}[<65;{x};{y}M")


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-connect-pty-") as temporary:
        root = Path(temporary)
        config = root / ".config"
        data = root / ".local" / "share"
        cache = root / ".cache"
        tools = root / "tools"
        tools.mkdir()
        clipboard = root / "clipboard.txt"
        clipboard.write_text("12345:clipboard-token\n")
        xclip = tools / "xclip"
        xclip.write_text(
            "#!/bin/sh\n"
            "case \"$*\" in\n"
            "  *' -o'*) cat \"$TEXTLT_TEST_CLIPBOARD\" ;;\n"
            "  *' -i'*) cat > \"$TEXTLT_TEST_CLIPBOARD\" ;;\n"
            "esac\n"
        )
        xclip.chmod(0o755)
        environment = dict(os.environ)
        environment.update(
            HOME=str(root),
            XDG_CONFIG_HOME=str(config),
            XDG_DATA_HOME=str(data),
            XDG_CACHE_HOME=str(cache),
            TERM="xterm-256color",
            LANG="C.UTF-8",
            PATH=f"{tools}:{os.defpath}",
            DISPLAY=":test",
            TEXTLT_TEST_CLIPBOARD=str(clipboard),
            GIT_CONFIG_NOSYSTEM="1",
            GIT_CONFIG_GLOBAL=str(root / "git-config"),
        )
        for key in ("SSH_CONNECTION", "SSH_TTY", "SSH_CLIENT", "WSL_INTEROP",
                    "WSL_DISTRO_NAME", "XDG_SESSION_TYPE", "WAYLAND_DISPLAY",
                    "WAYLAND_SOCKET"):
            environment.pop(key, None)

        private_config = config / "textlt"
        private_config.mkdir(parents=True)
        (private_config / "connect-settings.json").write_text(json.dumps({
            "display_name": "Desk Laptop", "listen_ip": "192.0.2.10", "listen_port": "54321",
        }))
        for tool in ("iptables", "ip6tables"):
            stub = tools / tool
            stub.write_text("#!/bin/sh\necho '-A INPUT -p tcp --dport 54321 -j DROP'\n")
            stub.chmod(0o755)
        (private_config / "telegram-settings.json").write_text(json.dumps({
            "authorized_chat_ids": ["1", "2"],
            "known_chats": [{"id": "1", "title": "Maya"}, {"id": "2", "title": "Build Room"}],
        }))
        (private_config / "irc-settings.json").write_text(json.dumps({
            "connections": [{"id": "fixture", "name": "Local Hub", "server": "localhost",
                             "port": 6667, "tls": False, "nickname": "tester", "username": "tester"}],
        }))

        with Terminal(str(Path(binary).resolve()), root, environment, 128, 36) as term:
            term.click("Options")
            term.send("\x1b[B" * 6 + "\r")
            term.wait_for("Conversations")
            term.position("Open a conversation")
            assert not any("Online apps" in row or "Server responses" in row for row in term.rows)

            term.click("New…")
            term.click("Pair a TextLT device")
            term.wait_for("Pair nearby")
            term.resize(80, 24)
            term.position("Diagnostics")
            term.position("Device name")
            term.position("Desk Laptop")
            assert not any("JSON" in row or "fingerprint" in row for row in term.rows)
            term.click("Desk Laptop")
            term.send("\x1b[F 2")
            term.wait_for("Desk Laptop 2")
            term.click("Advanced")
            assert term.wait_for("Certificate files")[1] > term.position("TCP port to share")[1]
            term.click("Certificate files")
            term.wait_for("Private key PEM path")
            term.click("Back")
            term.wait_for("Peer ID")
            term.click("Devices")
            term.click("Copy my details")
            term.wait_for("Copied.")
            details = json.loads(clipboard.read_text())
            assert details["name"] == "Desk Laptop 2" and details["port"] == 54321
            assert "private_key" not in details
            term.resize(128, 36)
            term.click("Paste device details")
            term.wait_for("These are your own details")
            term.send(ESC)
            term.wait_for("Pair nearby")
            details.update(name="Studio PC", peer_id="studio", fingerprint="AB" * 32,
                           pairing_code="TextLT1/studio/" + "AB" * 32)
            clipboard.write_text(json.dumps(details))
            term.click("Paste device details")
            term.wait_for("Save this device?")
            term.position("Studio PC")
            saved = private_config / "textlt-connections.json"
            assert not saved.exists()
            term.click("Save device")
            term.wait_for("Saved devices")
            assert json.loads(saved.read_text())["connections"][0]["name"] == "Studio PC"
            term.click("Diagnostics")
            term.wait_for("TextLT connection check")
            term.wait_for("Firewall")
            term.position("54321")
            term.position("47653")
            term.click("Copy report")
            term.wait_for("Report copied")
            report = clipboard.read_text()
            assert "LocalSend" not in report and "53317" not in report
            assert "fingerprint" not in report and "private_key" not in report
            if os.uname().sysname == "Linux":
                assert "blocking rule" in report, report
                term.click("Commands")
                term.wait_for("Copy command")
                term.click("Copy command")
                term.wait_for("Copied.")
                assert "54321" in clipboard.read_text() and "47653" in clipboard.read_text()
                term.send(ESC)
                term.wait_for("TextLT connection check")
            clipboard.write_text("12345:clipboard-token\n")
            term.click("Network")
            term.wait_for("Listen IPv4 or IPv6 address")
            term.position("Link-local example")
            term.send(ESC)
            term.wait_for("Pair a TextLT device")
            term.position("Send to a nearby device")
            term.position("Join IRC")
            term.click("Open a Telegram chat")
            term.click("Settings")
            term.wait_for("Telegram Settings")
            term.position("Test Connection")
            assert any("[x] Automatically reconnect" in row for row in term.rows)
            assert any("[ ] Start on application launch" in row for row in term.rows)
            term.click("Paste token")
            term.click("Show")
            term.wait_for("12345:clipboard-token")
            term.double_click("12345:clipboard-token")
            term.send("replacement-token")
            term.wait_for("replacement-token")
            term.send(ESC)
            term.wait_for("Back to Chats")

            term.click("Back to Chats")
            term.click("Maya")
            term.send("maya-draft")
            term.wait_for("maya-draft")
            term.click("Build Room")
            term.send("build-draft")
            term.wait_for("build-draft")
            assert not any("maya-draft" in row for row in term.rows)

            term.click("New…")
            term.click("Join IRC")
            term.click("Local Hub")
            term.click("Channel or nickname")
            term.send("FixtureNick")
            term.click("Open Private Chat")
            term.wait_for("Type a message")
            term.send("irc-draft")
            term.wait_for("irc-draft")

            term.click("Open in Split")
            term.wait_for("build-draft")
            left = term.position("irc-draft")
            right = term.position("build-draft")
            assert left[0] < right[0] and left[1] == right[1], term.rows
            term.click_at(*right)
            term.send("-active")
            term.wait_for("build-draft-active")
            term.position("irc-draft")

            # Click the first tab, keeping the other pane and its draft visible.
            term.click("Maya")
            term.wait_for("maya-draft")
            term.position("irc-draft")
            assert not any("build-draft-active" in row for row in term.rows)

            term.resize(70, 24)
            term.wait_for("maya-draft")
            assert not any("irc-draft" in row or "Manage connections" in row for row in term.rows)
            term.click(" Chats ")
            term.wait_for("Conversations")
            term.click("Build Room")
            term.wait_for("build-draft-active")

            term.resize(128, 36)
            term.wait_for("irc-draft")
            term.position("Close Split")

            term.click("Close Split")
            term.wait_for("build-draft-active")
            assert not any("irc-draft" in row for row in term.rows)
            # Closing the active tab keeps its draft available in the inbox.
            x, y = term.position("Build Room")
            close_x = term.rows[y - 1].index("×", x - 1) + 1
            term.click_at(close_x, y)
            assert not any("build-draft-active" in row for row in term.rows)
            term.click("Build Room")
            term.wait_for("build-draft-active")

            x, y = term.position("Maya")
            term.send(f"{ESC}[<2;{x};{y}M{ESC}[<2;{x};{y}m")
            term.wait_for("Open conversation")
            term.position("Clear all")
            term.send(ESC + "[B" + "\r")
            term.wait_for("maya-draft")
            term.position("build-draft-active")


if __name__ == "__main__":
    import sys

    run(sys.argv[1])
