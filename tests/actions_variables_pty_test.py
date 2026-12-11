import json
import os
from pathlib import Path
import sys
import tempfile

import editor_context_menu_pty_test as terminal_driver
from editor_context_menu_pty_test import Terminal


def edit_input(term, row, column, previous, new):
    x, _ = term.position(column)
    _, y = term.position(row)
    term.click_at((x + 2, y))
    term.send("\x1b[F" + "\x7f" * len(previous) + new)


def run(binary):
    with tempfile.TemporaryDirectory(prefix="textlt-action-variables-") as folder:
        root = Path(folder)
        storage = root / "data" / "textlt" / "actions.json"
        storage.parent.mkdir(parents=True)
        page = {"id": "page", "name": "Release", "items": [
            {"id": "item", "title": "Report", "tabs": [
                {"caption": "Copy Result", "content": "result=@total@"}
            ]},
        ]}
        storage.write_text(json.dumps({"format": "textlt-actions", "schema_version": 3,
            "groups": [{"id": "group", "name": "Smoke Group", "pages": [page]}]}))
        env = dict(os.environ, TERM="xterm-256color", XDG_CONFIG_HOME=str(root / "config"),
            XDG_DATA_HOME=str(root / "data"), XDG_STATE_HOME=str(root / "state"),
            XDG_CACHE_HOME=str(root / "cache"))
        env.pop("HOME", None)

        def open_page(term):
            term.click("Actions")
            term.wait_for("Release")
            term.click("Release")
            term.wait_for("Variables")

        def saved_page():
            doc = json.loads(storage.read_text())
            return next(group for group in doc["groups"] if group["id"] == "group")["pages"][0]

        with Terminal(binary, root, [], env) as term:
            open_page(term)
            term.click("Variables")
            term.wait_for("+ Variable")
            term.click("+ Variable")
            term.send("quantity")
            edit_input(term, "quantity", "Value or formula", "", "12")
            term.click("+ Variable")
            term.send("total")
            edit_input(term, "total", "Value or formula", "", "=ROUND(@quantity@*12.5,2)")
            term.wait_for("150")
            term.click("+ Option")
            term.wait_for("Option name")
            term.send("\x1b[F" + "\x7f" * len("Option 1") + "Staging")
            term.wait_for("Staging")
            term.click("Override")
            edit_input(term, "quantity", "Value or formula", "12", "4")
            term.wait_for("50")
            term.click("Save")
            term.wait_for("✓ Default")
            term.click("Staging")
            term.wait_for("✓ Staging")
            settings = saved_page()["variables"]
            assert settings["active_option"] == settings["options"][0]["id"], settings

            term.click_at(term.position("Report"), button=2)
            term.click("Edit Action")
            term.click("Preview")
            term.wait_for("result=50")
            term.click("Back")
            term.click("Insert Variable")
            term.click("@quantity@")
            term.send("\x13")
            term.wait_for("✓ Staging")
            assert saved_page()["items"][0]["tabs"][0]["content"] == "result=@total@@quantity@"

        with Terminal(binary, root, [], env) as term:
            open_page(term)
            term.wait_for("✓ Staging")
            term.click("Variables")
            term.wait_for("50")
            term.click("Inherit")
            term.wait_for("150")
            term.click("Cancel")
            assert saved_page()["variables"] == settings


def run_functions(binary, compact=False):
    with tempfile.TemporaryDirectory(prefix="textlt-action-functions-") as folder:
        root = Path(folder)
        storage = root / "data" / "textlt" / "actions.json"
        storage.parent.mkdir(parents=True)
        settings = {
            "active_option": "staging",
            "definitions": [{"id": key, "name": key, "input": value} for key, value in [
                ("report_date", "baseline"),
                ("quantity", "4"),
                ("label", '=IF(@quantity@>3,"bulk","standard")'),
            ]],
            "options": [{"id": "staging", "name": "Staging", "overrides": {}}],
        }
        storage.write_text(json.dumps({"format": "textlt-actions", "schema_version": 3, "groups": [
            {"id": "group", "name": "Formula Builder", "pages": [
                {"id": "page", "name": "Release", "items": [], "variables": settings},
            ]},
        ]}))
        env = dict(os.environ, TERM="xterm-256color", XDG_CONFIG_HOME=str(root / "config"),
            XDG_DATA_HOME=str(root / "data"), XDG_STATE_HOME=str(root / "state"),
            XDG_CACHE_HOME=str(root / "cache"))
        env.pop("HOME", None)

        def open_function(term, row):
            x, _ = term.position("f(x)")
            _, y = term.position(row)
            term.click_at((x, y))
            term.wait_for(f"Staging / {row}")

        with Terminal(binary, root, [], env) as term:
            term.click("Actions")
            term.wait_for("Release")
            term.click("Release")
            term.click("Variables")
            open_function(term, "report_date")
            term.send("TODAY")
            x, y = term.wait_for("TODAY")
            term.click_at((x + 2, y + 1))
            term.wait_for("Keep date")
            if compact:
                term.wait_for("Change function")
            term.click("Keep date")
            term.click("dd.mm.yyyy")
            term.wait_for('=TEXT(TODAY(),"dd.mm.yyyy")')
            term.click("Apply Formula")
            term.wait_for("Value or formula")

            open_function(term, "label")
            term.wait_for("If true")
            term.click("@quantity@>3")
            term.send("\x1b[F" + "\x7f" * len("@quantity@>3"))
            term.click("@ Variable")
            term.click("@quantity@")
            term.send(">3")
            term.click("bulk")
            term.send("\x1b[F\x7f\x7f\x7f\x7fready")
            term.wait_for('=IF(@quantity@>3,"ready","standard")')
            term.click("Apply Formula")
            term.wait_for("Value or formula")

            open_function(term, "report_date")
            term.wait_for('=TEXT(TODAY(),"dd.mm.yyyy")')
            if compact:
                term.click("Change function")
            term.click("Search functions")
            term.send("ROUND\r")
            term.wait_for("Enter Number.")
            term.click("Apply Formula")
            term.wait_for("Enter Number.")
            term.send("\x1b")
            term.wait_for("Value or formula")
            term.send("\x13")
            term.wait_for("✓ Staging")

        doc = json.loads(storage.read_text())
        group = next(group for group in doc["groups"] if group["id"] == "group")
        variables = group["pages"][0]["variables"]
        assert variables["definitions"] == settings["definitions"], variables
        assert variables["options"][0]["overrides"] == {
            "report_date": '=TEXT(TODAY(),"dd.mm.yyyy")',
            "label": '=IF(@quantity@>3,"ready","standard")',
        }, variables


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve())
    run(binary)
    run_functions(binary)
    terminal_driver.WIDTH = 104
    run_functions(binary, compact=True)
