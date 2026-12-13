"""Run with a loopback socket to verify clearing a populated Connect chat."""
import json
import os
from pathlib import Path
import socket
import sys
import tempfile

from connect_workspace_pty_test import ESC, Terminal


def right_click(term, label):
    x, y = term.position(label)
    term.send(f"{ESC}[<2;{x};{y}M{ESC}[<2;{x};{y}m")
    term.wait_for("Clear all")
    term.click("Clear all")
    term.wait_for("Clear local history")


def run(binary):
    with tempfile.TemporaryDirectory() as directory, socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(6)
        root = Path(directory)
        config = root / ".config" / "textlt"
        config.mkdir(parents=True)
        (config / "irc-settings.json").write_text(json.dumps({"connections": [{
            "id": "fixture", "name": "Local Hub", "server": "127.0.0.1",
            "port": listener.getsockname()[1], "tls": False, "nickname": "tester",
            "username": "tester", "start_on_launch": True, "auto_reconnect": False,
        }]}))
        env = dict(os.environ, HOME=directory, XDG_CONFIG_HOME=str(config.parent),
                   XDG_DATA_HOME=str(root / "data"), XDG_STATE_HOME=str(root / "state"),
                   XDG_CACHE_HOME=str(root / "cache"), TERM="xterm-256color", LANG="C.UTF-8")
        with Terminal(str(Path(binary).resolve()), root, env, 110, 32) as term:
            term.click("Options")
            term.send((ESC + "[B") * 6 + "\r")
            with listener.accept()[0] as peer:
                peer.settimeout(5)
                registration = b""
                while b"USER " not in registration:
                    chunk = peer.recv(4096)
                    assert chunk
                    registration += chunk
                peer.sendall(b":fixture 001 tester :Welcome\r\n"
                             b":Ada!u@h PRIVMSG tester :first-message\r\n"
                             b":Ada!u@h PRIVMSG tester :second-message\r\n"
                             b":Bob!u@h PRIVMSG tester :other-conversation\r\n")
                term.click_at(*term.wait_for("Ada"))
                term.wait_for("second-message")
                term.send("unsent-draft")
                right_click(term, "first-message")
                term.click("Cancel")
                term.position("second-message")
                right_click(term, "first-message")
                term.click("Clear all messages")
                term.wait_for("No messages yet")
                term.wait_for("unsent-draft")
                assert not any("first-message" in row or "second-message" in row for row in term.rows)
                term.click("Bob")
                term.wait_for("other-conversation")


if __name__ == "__main__":
    run(sys.argv[1])
