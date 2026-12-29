#!/usr/bin/env python3
"""Black-box integration tests for omarchy-pm.

Every test runs against temporary data/plugins/backup directories, a fake
`omarchy` executable and a local catalog HTTP server. Nothing touches the real
Omarchy configuration.
"""

import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

BINARY = None
SERVER = None
SERVER_URL = None

CATALOG = {
    "generatedAt": "2026-12-21T00:00:00.000Z",
    "stateSchemaVersion": 2,
    "mode": "production",
    "warnings": [],
    "plugins": [
        {
            "id": "acme.weather",
            "name": "Acme Weather",
            "description": "A pastel weather widget for the bar.",
            "author": "Acme",
            "version": "1.2.3",
            "category": "Widgets",
            "tags": ["weather"],
            "kind": "Bar widget",
            "status": "Available",
            "repo": "https://github.com/acme/acme.weather",
            "sourceType": "community",
            "installAvailable": True,
            "installCommand": "omarchy plugin add https://github.com/acme/acme.weather.git --enable",
            "license": "MIT",
            "stars": 42,
        },
        {
            "id": "org.demo.installed",
            "name": "Demo Installed",
            "description": "An official plugin installed from the catalog.",
            "author": "Demo",
            "version": "2.0.0",
            "category": "System",
            "tags": ["demo"],
            "kind": "Service",
            "status": "Available",
            "repo": "https://github.com/demo/org.demo.installed",
            "sourceType": "community",
            "installAvailable": True,
            "installCommand": "omarchy plugin add https://github.com/demo/org.demo.installed.git --enable",
            "license": "MIT",
            "stars": 7,
        },
        {
            "id": "org.demo.removed",
            "name": "Demo Removed",
            "description": "A second installable official catalog plugin.",
            "author": "Demo",
            "version": "0.9.0",
            "category": "Productivity",
            "tags": ["demo"],
            "kind": "Overlay",
            "status": "Available",
            "repo": "https://github.com/demo/org.demo.removed",
            "sourceType": "community",
            "installAvailable": True,
            "installCommand": "omarchy plugin add https://github.com/demo/org.demo.removed.git --enable",
            "license": "MIT",
            "stars": 1,
        },
    ],
}

FAKE_OMARCHY = r'''#!/usr/bin/python3
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time

state_path = pathlib.Path(os.environ["FAKE_OMARCHY_STATE"])
plugins_dir = pathlib.Path(os.environ["OMARCHY_PM_PLUGINS_DIR"])
args = sys.argv[1:]


def load():
    if state_path.exists():
        return json.loads(state_path.read_text())
    return {"plugins": {}, "calls": []}


def save(state):
    tmp = state_path.with_suffix(".tmp")
    tmp.write_text(json.dumps(state))
    os.replace(tmp, state_path)


def record():
    state = load()
    state.setdefault("calls", []).append(args)
    save(state)


def fail(message):
    print("fake-omarchy: " + message, file=sys.stderr)
    sys.exit(1)


record()
marker = os.environ.get("FAKE_OMARCHY_MARKER")
if marker and args[:2] == ["plugin", "add"]:
    pathlib.Path(marker).write_text("add-started\n")
sleep_s = float(os.environ.get("FAKE_OMARCHY_SLEEP_ADD", "0") or "0")
if sleep_s > 0 and args[:2] == ["plugin", "add"]:
    time.sleep(sleep_s)

if not args or args[0] != "plugin":
    fail("unsupported command: " + " ".join(args))
cmd = args[1] if len(args) > 1 else ""
rest = args[2:]
state = load()

if cmd == "list":
    out = []
    for pid, info in sorted(state.get("plugins", {}).items()):
        out.append({
            "id": pid,
            "name": info.get("name", pid),
            "kinds": info.get("kinds", []),
            "enabled": bool(info.get("enabled", False)),
            "active": False,
            "canDisable": bool(info.get("canDisable", True)),
            "firstParty": bool(info.get("firstParty", False)),
            "clonedFrom": info.get("clonedFrom", ""),
        })
    print(json.dumps(out))
    sys.exit(0)

if cmd == "catalog":
    out = []
    if plugins_dir.is_dir():
        for entry in sorted(plugins_dir.iterdir()):
            if entry.name.startswith("."):
                continue
            manifest = entry / "manifest.json"
            if manifest.is_file():
                try:
                    data = json.loads(manifest.read_text())
                except Exception:
                    continue
                pid = data.get("id", entry.name)
                out.append({
                    "id": pid,
                    "name": data.get("name", pid),
                    "description": data.get("description", ""),
                    "kinds": data.get("kinds", []),
                    "firstParty": pid.startswith("omarchy."),
                    "manifestPath": str(manifest),
                    "sourceDir": str(entry),
                    "entryPoints": data.get("entryPoints", {}),
                    "barWidget": data.get("barWidget"),
                    "bar": data.get("bar"),
                })
    print(json.dumps(out))
    sys.exit(0)

if cmd == "enable":
    if not rest:
        fail("plugin id is required")
    pid = rest[0]
    info = state.setdefault("plugins", {}).get(pid)
    if info is None:
        if not (plugins_dir / pid).exists():
            fail("plugin '%s' is not known" % pid)
        info = {"name": pid, "kinds": [], "enabled": False, "canDisable": True, "firstParty": False}
        state["plugins"][pid] = info
    info["enabled"] = True
    save(state)
    print("Enabled " + pid)
    sys.exit(0)

if cmd == "disable":
    if not rest:
        fail("plugin id is required")
    pid = rest[0]
    info = state.setdefault("plugins", {}).get(pid)
    if info is None:
        fail("plugin '%s' is not known" % pid)
    info["enabled"] = False
    save(state)
    print("Disabled " + pid)
    sys.exit(0)

if cmd == "add":
    url = next((a for a in rest if not a.startswith("--")), "")
    if not url.startswith("https://"):
        fail("refusing non-https url")
    pid = url.rstrip("/").split("/")[-1]
    if pid.endswith(".git"):
        pid = pid[:-4]
    target = plugins_dir / pid
    if target.exists() or target.is_symlink():
        fail("plugin '%s' is already installed" % pid)
    plugins_dir.mkdir(parents=True, exist_ok=True)
    target.mkdir()
    (target / "manifest.json").write_text(json.dumps({
        "schemaVersion": 1,
        "id": pid,
        "name": "Acme Weather",
        "version": "1.2.3",
        "author": "Acme",
        "description": "A pastel weather widget for the bar.",
        "kinds": ["bar-widget"],
        "entryPoints": {"barWidget": "BarWidget.qml"},
    }))
    (target / "BarWidget.qml").write_text("// fake installed plugin\n")
    git = shutil.which("git")
    if git:
        subprocess.run([git, "init", "-q", str(target)], check=False,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([git, "-C", str(target), "remote", "add", "origin", url], check=False,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    state = load()
    state.setdefault("plugins", {})[pid] = {
        "name": "Acme Weather",
        "kinds": ["bar-widget"],
        "enabled": "--enable" in rest,
        "active": False,
        "canDisable": True,
        "firstParty": False,
    }
    save(state)
    print("Added %s into %s" % (pid, target))
    sys.exit(0)

if cmd == "remove":
    pid = next((a for a in rest if not a.startswith("--")), "")
    if not pid:
        fail("plugin id is required")
    target = plugins_dir / pid
    if target.is_symlink() or target.is_file():
        target.unlink()
    elif target.is_dir():
        shutil.rmtree(target)
    else:
        fail("plugin '%s' is not installed" % pid)
    state = load()
    state.setdefault("plugins", {}).pop(pid, None)
    save(state)
    print("Removed " + pid)
    sys.exit(0)

fail("unsupported plugin command: " + cmd)
'''


class QuietHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/catalog.json":
            body = json.dumps(CATALOG).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif path == "/oversized.json":
            body = b'{"plugins":[]}' + b" " * 8192
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif path == "/oversized-stream.json":
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.end_headers()
            try:
                for _ in range(16):
                    self.wfile.write(b" " * 512)
                    self.wfile.flush()
                self.wfile.write(b'{"plugins":[]}')
            except (BrokenPipeError, ConnectionResetError):
                pass
        else:
            self.send_response(404)
            self.end_headers()

    def log_message(self, fmt, *args):
        pass


def setUpModule():
    global SERVER, SERVER_URL
    SERVER = http.server.ThreadingHTTPServer(("127.0.0.1", 0), QuietHandler)
    SERVER_URL = "http://127.0.0.1:%d/catalog.json" % SERVER.server_address[1]
    thread = threading.Thread(target=SERVER.serve_forever, daemon=True)
    thread.start()


def tearDownModule():
    if SERVER:
        SERVER.shutdown()
        SERVER.server_close()


class CliTest(unittest.TestCase):
    maxDiff = None

    def setUp(self):
        global BINARY
        if BINARY is None:
            BINARY = os.environ.get("OMARCHY_PM_BIN") or (sys.argv[1] if len(sys.argv) > 1 else "omarchy-pm")
            if not Path(BINARY).is_absolute():
                found = shutil.which(BINARY)
                if found:
                    BINARY = found
        self.tmp = tempfile.TemporaryDirectory(prefix="omarchy-pm-cli-")
        self.root = Path(self.tmp.name)
        self.home = self.root / "home"
        self.home.mkdir()
        self.data = self.root / "data"
        self.backups = self.data / "backups"
        self.plugins = self.root / "plugins"
        self.plugins.mkdir(parents=True)
        self.state_file = self.root / "fake-state.json"
        self.state_file.write_text(json.dumps({"plugins": {}, "calls": []}))
        self.fake_omarchy = self.root / "fake-omarchy"
        self.fake_omarchy.write_text(FAKE_OMARCHY)
        self.fake_omarchy.chmod(0o755)
        self.fake_shell = self.root / "fake-omarchy-shell"
        self.fake_shell.write_text("#!/bin/sh\necho \"fake-omarchy-shell $*\"\n# never call the real live omarchy-shell\nexit 0\n")
        self.fake_shell.chmod(0o755)
        self.env = os.environ.copy()
        self.env.update({
            "HOME": str(self.home),
            "XDG_DATA_HOME": str(self.home / ".local/share"),
            "XDG_CONFIG_HOME": str(self.home / ".config"),
            "XDG_CACHE_HOME": str(self.home / ".cache"),
            "OMARCHY_PM_DATA_DIR": str(self.data),
            "OMARCHY_PM_BACKUP_DIR": str(self.backups),
            "OMARCHY_PM_PLUGINS_DIR": str(self.plugins),
            "OMARCHY_PM_CATALOG_URL": SERVER_URL,
            "OMARCHY_PM_OMARCHY_BIN": str(self.fake_omarchy),
            "OMARCHY_PM_SHELL_BIN": str(self.fake_shell),
            "OMARCHY_PM_LOCK_TIMEOUT_MS": "3000",
            "FAKE_OMARCHY_STATE": str(self.state_file),
        })
        for key in ("FAKE_OMARCHY_SLEEP_ADD", "FAKE_OMARCHY_MARKER"):
            self.env.pop(key, None)

    def tearDown(self):
        self.tmp.cleanup()

    # -- helpers ---------------------------------------------------------
    def run_cli(self, *args, extra_env=None, timeout=90, cwd=None):
        env = self.env.copy()
        if extra_env:
            env.update(extra_env)
        return subprocess.run(
            [BINARY, *args],
            env=env,
            cwd=str(cwd or self.root),
            capture_output=True,
            text=True,
            timeout=timeout,
        )

    def run_json(self, *args, expect=0, extra_env=None):
        proc = self.run_cli(*args, extra_env=extra_env)
        self.assertEqual(proc.returncode, expect,
                         msg="args=%r\nstdout=%s\nstderr=%s" % (args, proc.stdout, proc.stderr))
        try:
            doc = json.loads(proc.stdout)
        except Exception as exc:
            self.fail("stdout was not one JSON document: %s\nstdout=%r\nstderr=%r" % (exc, proc.stdout, proc.stderr))
        self.assertEqual(set(doc.keys()), {"ok", "data", "error", "warnings"},
                         msg="bad envelope keys: %r" % doc)
        self.assertEqual(doc["ok"], expect == 0, msg=doc)
        if expect == 0:
            self.assertIsNone(doc["error"])
        else:
            self.assertIsInstance(doc["error"], dict)
            self.assertIn("code", doc["error"])
            self.assertIn("message", doc["error"])
            self.assertIsNone(doc["data"])
        return doc

    def state(self):
        return json.loads(self.state_file.read_text())

    def save_state(self, state):
        self.state_file.write_text(json.dumps(state))

    def calls(self):
        return self.state().get("calls", [])

    def mutating_calls(self):
        mutating = {("plugin", "add"), ("plugin", "enable"), ("plugin", "disable"), ("plugin", "remove")}
        return [c for c in self.calls() if tuple(c[:2]) in mutating]

    def make_plugin(self, pid, name=None, version="1.0.0", kinds=None, enabled=True,
                    git_remote=None, extra_files=None):
        manifest = {
            "schemaVersion": 1,
            "id": pid,
            "name": name or pid,
            "version": version,
            "author": "Tester",
            "description": "Fixture plugin " + pid,
            "kinds": kinds or ["bar-widget"],
            "entryPoints": {"barWidget": "BarWidget.qml"},
        }
        directory = self.plugins / pid
        directory.mkdir(parents=True, exist_ok=True)
        (directory / "manifest.json").write_text(json.dumps(manifest))
        (directory / "BarWidget.qml").write_text("// fixture for %s\n" % pid)
        for rel, content in (extra_files or {}).items():
            path = directory / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content)
        if git_remote:
            subprocess.run(["git", "init", "-q", str(directory)], check=True)
            subprocess.run(["git", "-C", str(directory), "remote", "add", "origin", git_remote], check=True)
        state = self.state()
        state.setdefault("plugins", {})[pid] = {
            "name": manifest["name"],
            "kinds": manifest["kinds"],
            "enabled": enabled,
            "active": False,
            "canDisable": True,
            "firstParty": False,
        }
        self.save_state(state)

    def history(self):
        return self.run_json("history", "list", "--json")["data"]

    def history_events(self):
        data = self.history()
        return data.get("events", data.get("history", []))

    # -- tests -----------------------------------------------------------
    def test_help_version_and_invalid_arguments(self):
        proc = self.run_cli("--version")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("omarchy-pm", proc.stdout)
        proc = self.run_cli("--help")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("catalog list", proc.stdout)
        self.assertIn("--dry-run", proc.stdout)

        doc = self.run_json("bogus", "--json", expect=2)
        self.assertIn(doc["error"]["code"], {"unknown_command", "invalid_arguments"})
        doc = self.run_json("catalog", "list", "--origin", "nope", "--json", expect=2)
        self.assertIn(doc["error"]["code"], {"invalid_argument", "invalid_arguments"})
        doc = self.run_json("catalog", "list", "--limit", "abc", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "invalid_argument")
        doc = self.run_json("status", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "invalid_arguments")
        doc = self.run_json("origin", "set", "acme.weather", "bogus", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "invalid_arguments")

    def test_guide_command_and_env_override(self):
        doc = self.run_json("guide", "--json")
        self.assertIn("content", doc["data"])
        self.assertIn("Safety rules", doc["data"]["content"])
        self.assertTrue(Path(doc["data"]["path"]).is_file())

        custom = self.root / "custom-guide.md"
        custom.write_text("# Custom guide\n")
        doc = self.run_json("guide", "--json", extra_env={"OMARCHY_PM_GUIDE": str(custom)})
        self.assertEqual(Path(doc["data"]["path"]).resolve(), custom.resolve())
        self.assertEqual(doc["data"]["content"], "# Custom guide\n")

        doc = self.run_json("guide", "--json", expect=4,
                            extra_env={"OMARCHY_PM_GUIDE": str(self.root / "missing.md")})
        self.assertEqual(doc["error"]["code"], "guide_not_found")

        doc = self.run_json("guide", "--dry-run", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "invalid_option")

    def test_no_logs_omits_logs_from_success_only(self):
        doc = self.run_json("status", "acme.weather", "--json")
        self.assertIn("logs", doc["data"])
        self.assertTrue(doc["data"]["logs"])

        doc = self.run_json("status", "acme.weather", "--no-logs", "--json")
        self.assertNotIn("logs", doc["data"])
        self.assertEqual(doc["data"]["id"], "acme.weather")

        doc = self.run_json("catalog", "list", "--no-logs", "--json")
        self.assertNotIn("logs", doc["data"])
        self.assertIn("items", doc["data"])

        # Errors keep their diagnostics even with --no-logs.
        doc = self.run_json("status", "does.not.exist", "--no-logs", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "plugin_not_found")

    def test_json_envelope_is_default_for_piped_output(self):
        proc = self.run_cli("catalog", "list")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        doc = json.loads(proc.stdout)
        self.assertEqual(set(doc.keys()), {"ok", "data", "error", "warnings"})
        self.assertTrue(doc["ok"])
        self.assertIn("items", doc["data"])

    def test_catalog_list_status_and_filters(self):
        doc = self.run_json("catalog", "list", "--refresh", "--json")
        records = doc["data"].get("items", doc["data"].get("records", doc["data"].get("plugins", [])))
        self.assertEqual(len(records), 3)
        by_id = {r["id"]: r for r in records}
        self.assertEqual(by_id["acme.weather"]["origin"], "official")
        self.assertEqual(by_id["acme.weather"]["state"], "not_installed")
        self.assertFalse(by_id["acme.weather"]["installed"])
        self.assertTrue(Path(self.data / "catalog-cache.json").exists())

        doc = self.run_json("catalog", "list", "--search", "weather", "--origin", "official", "--json")
        records = doc["data"].get("items", doc["data"].get("records", doc["data"].get("plugins", [])))
        self.assertEqual([r["id"] for r in records], ["acme.weather"])

        doc = self.run_json("status", "acme.weather", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "official")
        self.assertEqual(record["state"], "not_installed")
        self.assertEqual(record["catalogVersion"], "1.2.3")

        doc = self.run_json("status", "does.not.exist", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "plugin_not_found")

    def test_enable_official_installs_then_enables_and_is_idempotent(self):
        # Without --yes in JSON mode the security gate returns confirmation_required.
        doc = self.run_json("enable", "acme.weather", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "confirmation_required")
        self.assertEqual(self.mutating_calls(), [], self.calls())
        self.assertFalse((self.plugins / "acme.weather").exists())

        # Dry-run is side-effect free and shows the install+enable plan.
        doc = self.run_json("enable", "acme.weather", "--dry-run", "--json")
        self.assertTrue(doc["data"]["dryRun"])
        self.assertEqual(self.mutating_calls(), [], self.calls())
        self.assertFalse((self.plugins / "acme.weather").exists())
        self.assertFalse((self.data / "history.json").exists())

        doc = self.run_json("enable", "acme.weather", "--yes", "--json")
        self.assertTrue(doc["data"].get("changed", True))
        self.assertTrue((self.plugins / "acme.weather").is_dir())
        self.assertTrue(self.state()["plugins"]["acme.weather"]["enabled"])
        calls = self.calls()
        add_calls = [c for c in calls if c[:2] == ["plugin", "add"]]
        enable_calls = [c for c in calls if c[:2] == ["plugin", "enable"]]
        self.assertEqual(len(add_calls), 1)
        self.assertIn("acme.weather", enable_calls[0])
        logs = doc["data"].get("logs", [])
        self.assertTrue(any(l.get("step") in ("install", "plugin_add") or "add" in str(l.get("argv", [])) for l in logs), logs)

        events = self.history_events()
        actions = [e["action"] for e in events]
        self.assertIn("installed", actions)
        self.assertIn("enabled", actions)
        for event in events:
            for key in ("pluginId", "origin", "action", "timestamp", "status", "backupArchive", "version"):
                self.assertIn(key, event)
            self.assertEqual(event["status"], "success")
            self.assertEqual(event["origin"], "official")
        # history list is newest first
        self.assertEqual(events[0]["action"], "enabled")
        self.assertEqual(events[1]["action"], "installed")
        hist_before = len(events)

        doc = self.run_json("enable", "acme.weather", "--yes", "--json")
        self.assertFalse(doc["data"].get("changed", True))
        self.assertTrue(doc["warnings"])
        self.assertEqual(len(self.history_events()), hist_before)

    def test_enable_custom_never_installs_from_web(self):
        self.make_plugin("com.example.custom", name="Custom Local", enabled=False)
        doc = self.run_json("enable", "com.example.custom", "--yes", "--json")
        self.assertTrue(doc["data"].get("changed", True))
        self.assertFalse(any(c[:2] == ["plugin", "add"] for c in self.calls()), self.calls())
        self.assertTrue(self.state()["plugins"]["com.example.custom"]["enabled"])
        events = self.history_events()
        self.assertEqual(events[0]["action"], "enabled")
        self.assertEqual(events[0]["origin"], "custom")

        doc = self.run_json("enable", "com.example.unknown", "--yes", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "plugin_not_found")

    def test_disable_official_disables_and_uninstalls(self):
        self.make_plugin("org.demo.installed", name="Demo Installed", version="2.0.0",
                         kinds=["service"], enabled=True,
                         git_remote="https://github.com/demo/org.demo.installed.git")

        doc = self.run_json("status", "org.demo.installed", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "official")
        self.assertEqual(record["state"], "enabled")

        doc = self.run_json("disable", "org.demo.installed", "--dry-run", "--json")
        self.assertTrue(doc["data"]["dryRun"])
        self.assertTrue((self.plugins / "org.demo.installed").exists())
        self.assertEqual(self.mutating_calls(), [], self.calls())

        doc = self.run_json("disable", "org.demo.installed", "--yes", "--json")
        self.assertTrue(doc["data"].get("changed", True))
        self.assertFalse((self.plugins / "org.demo.installed").exists())
        self.assertNotIn("org.demo.installed", self.state()["plugins"])
        calls = self.mutating_calls()
        self.assertEqual(calls[0][:3], ["plugin", "disable", "org.demo.installed"])
        self.assertEqual(calls[1][:3], ["plugin", "remove", "org.demo.installed"])
        events = self.history_events()
        self.assertEqual(events[0]["action"], "disabled_and_uninstalled")
        self.assertEqual(events[0]["origin"], "official")
        self.assertEqual(events[0]["status"], "success")

        # Now not installed: disable is an idempotent successful no-op.
        doc = self.run_json("disable", "org.demo.installed", "--yes", "--json")
        self.assertFalse(doc["data"].get("changed", True))
        self.assertTrue(doc["warnings"])

    def test_disable_custom_only_disables_and_keeps_files(self):
        self.make_plugin("com.example.custom", name="Custom Local", enabled=True,
                         extra_files={"notes.txt": "user code that must survive\n"})
        doc = self.run_json("status", "com.example.custom", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "custom")
        self.assertEqual(record["state"], "enabled")

        doc = self.run_json("disable", "com.example.custom", "--dry-run", "--json")
        self.assertTrue(doc["data"]["dryRun"])
        self.assertEqual(self.mutating_calls(), [], self.calls())

        doc = self.run_json("disable", "com.example.custom", "--yes", "--json")
        self.assertTrue(doc["data"].get("changed", True))
        self.assertTrue((self.plugins / "com.example.custom").is_dir())
        self.assertEqual((self.plugins / "com.example.custom" / "notes.txt").read_text(),
                         "user code that must survive\n")
        self.assertFalse(self.state()["plugins"]["com.example.custom"]["enabled"])
        calls = self.calls()
        self.assertFalse(any(c[:2] == ["plugin", "remove"] for c in calls), calls)
        self.assertFalse(any(c[:2] == ["plugin", "add"] for c in calls), calls)
        events = self.history_events()
        self.assertEqual(events[0]["action"], "disabled_local")
        self.assertEqual(events[0]["origin"], "custom")
        self.assertEqual(events[0]["status"], "success")

        # Already disabled: idempotent no-op, no duplicate history.
        doc = self.run_json("disable", "com.example.custom", "--yes", "--json")
        self.assertFalse(doc["data"].get("changed", True))
        self.assertEqual(len(self.history_events()), 1)

    def test_delete_custom_requires_backup_and_dry_run_has_no_side_effects(self):
        self.make_plugin("com.example.custom", name="Custom Local", enabled=True,
                         extra_files={"notes.txt": "precious\n", "sub/data.txt": "x" * 4000})

        doc = self.run_json("delete", "com.example.custom", "--dry-run", "--json")
        data = doc["data"]
        self.assertTrue(data["dryRun"])
        backup_path = data.get("plannedBackupPath") or data.get("backupArchive") or data.get("backup", {}).get("archivePath")
        self.assertTrue(backup_path, data)
        self.assertTrue(str(backup_path).startswith(str(self.backups)))
        self.assertTrue(str(backup_path).endswith(".tar.xz"))
        deletion_command = data.get("deleteCommand") or data.get("deletionCommand") or data.get("backup", {}).get("deleteCommand")
        self.assertIn("rm -rf --", deletion_command or "")
        self.assertIn("com.example.custom", deletion_command or "")
        self.assertFalse(self.backups.exists())
        self.assertFalse((self.data / "history.json").exists())
        self.assertEqual(self.mutating_calls(), [], self.calls())
        self.assertTrue((self.plugins / "com.example.custom").exists())

        # Non-interactive without --yes asks for confirmation and changes nothing.
        doc = self.run_json("delete", "com.example.custom", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "confirmation_required")
        self.assertTrue((self.plugins / "com.example.custom").exists())
        self.assertFalse(self.backups.exists())

        proc = subprocess.run([BINARY, "delete", "com.example.custom", "--json", "--yes"],
                              env=self.env, capture_output=True, text=True, timeout=90)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        doc = json.loads(proc.stdout)
        data = doc["data"]
        self.assertTrue(data.get("changed", True))
        archive = data.get("backupArchive") or data.get("archivePath") or data.get("backup", {}).get("archivePath")
        self.assertTrue(archive)
        archive_path = Path(archive)
        self.assertTrue(archive_path.exists(), data)
        self.assertGreater(archive_path.stat().st_size, 0)
        self.assertTrue(archive_path.name.endswith(".tar.xz"))
        self.assertIn("-9e", json.dumps(data), "xz -9e must be visible in the action logs")
        listing = subprocess.run(["tar", "-tJf", str(archive_path)], capture_output=True, text=True)
        self.assertEqual(listing.returncode, 0, listing.stderr)
        self.assertIn("com.example.custom", listing.stdout)
        sidecar = Path(str(archive_path) + ".meta.json")
        self.assertTrue(sidecar.exists())
        meta = json.loads(sidecar.read_text())
        self.assertEqual(meta["pluginId"], "com.example.custom")
        self.assertEqual(meta["origin"], "custom")
        self.assertFalse((self.plugins / "com.example.custom").exists())
        events = self.history_events()
        self.assertEqual(events[0]["action"], "backed_up_and_deleted")
        self.assertEqual(events[0]["status"], "success")
        self.assertEqual(events[0]["backupArchive"], str(archive_path))
        self.assertEqual(events[0]["origin"], "custom")

        # Delete is only for custom/local plugins.
        doc = self.run_json("delete", "acme.weather", "--yes", "--json", expect=2)
        self.assertFalse(doc["ok"])

    def test_delete_blocks_when_backup_fails_exit3(self):
        self.make_plugin("com.example.custom", name="Custom Local", enabled=True)
        bad_backup = "/dev/null/omarchy-pm-backups-cannot-exist"
        proc = self.run_cli("delete", "com.example.custom", "--yes", "--json",
                            extra_env={"OMARCHY_PM_BACKUP_DIR": bad_backup})
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        doc = json.loads(proc.stdout)
        self.assertFalse(doc["ok"])
        self.assertEqual(doc["error"]["code"], "backup_failed")
        self.assertTrue((self.plugins / "com.example.custom").is_dir())
        self.assertTrue(self.state()["plugins"]["com.example.custom"]["enabled"])
        self.assertFalse(any(c[:2] == ["plugin", "disable"] for c in self.calls()), self.calls())
        events = self.history_events()
        self.assertTrue(events)
        self.assertEqual(events[0]["action"], "backed_up_and_deleted")
        self.assertEqual(events[0]["status"], "failed")

        proc = self.run_cli("backup", "create", "com.example.custom", "--yes", "--json",
                            extra_env={"OMARCHY_PM_BACKUP_DIR": bad_backup})
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertFalse(json.loads(proc.stdout)["ok"])

    def test_delete_symlink_preserves_external_target(self):
        target = self.root / "external-target"
        target.mkdir()
        (target / "manifest.json").write_text(json.dumps({
            "schemaVersion": 1, "id": "linked.plugin", "name": "Linked Plugin",
            "version": "0.1.0", "kinds": ["bar-widget"],
        }))
        (target / "sentinel.txt").write_text("do not delete me\n")
        link = self.plugins / "linked.plugin"
        link.symlink_to(target, target_is_directory=True)
        state = self.state()
        state["plugins"]["linked.plugin"] = {
            "name": "Linked Plugin", "kinds": ["bar-widget"], "enabled": False,
            "active": False, "canDisable": True, "firstParty": False,
        }
        self.save_state(state)

        doc = self.run_json("status", "linked.plugin", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "custom")
        self.assertIn(record.get("originReason", ""), {"symlink", "not_in_catalog"})
        self.assertTrue(record.get("isSymlink", False))

        doc = self.run_json("delete", "linked.plugin", "--dry-run", "--json")
        deletion_command = doc["data"].get("deleteCommand") or doc["data"].get("backup", {}).get("deleteCommand")
        self.assertIn("rm -f --", deletion_command or "")

        doc = self.run_json("delete", "linked.plugin", "--yes", "--json")
        self.assertFalse(link.exists() or link.is_symlink())
        self.assertTrue(target.is_dir())
        self.assertEqual((target / "sentinel.txt").read_text(), "do not delete me\n")
        archive = doc["data"].get("backupArchive") or doc["data"].get("backup", {}).get("archivePath")
        listing = subprocess.run(["tar", "-tvJf", archive], capture_output=True, text=True)
        self.assertEqual(listing.returncode, 0, listing.stderr)
        self.assertIn("linked.plugin", listing.stdout)
        self.assertIn("->", listing.stdout)

    def test_backup_create_and_restore_roundtrip(self):
        self.make_plugin("com.example.custom", name="Custom Local", enabled=False,
                         extra_files={"notes.txt": "restore me\n", "nested/file.txt": "hello"})
        doc = self.run_json("backup", "create", "com.example.custom", "--json")
        archive = doc["data"].get("backupArchive") or doc["data"].get("archivePath") or doc["data"].get("backup", {}).get("archivePath")
        self.assertTrue(archive and Path(archive).exists(), doc)
        self.assertTrue((self.plugins / "com.example.custom").exists())
        events = self.history_events()
        self.assertEqual(events[0]["action"], "backed_up")
        self.assertEqual(events[0]["status"], "success")

        # Restore refuses to overwrite an existing plugin path (dry-run and real).
        doc = self.run_json("backup", "restore", archive, "--dry-run", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "target_exists")
        doc = self.run_json("backup", "restore", archive, "--yes", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "target_exists")

        # Remove via delete, preview the restore with --dry-run (no side effects),
        # then restore the archive for real.
        self.run_json("delete", "com.example.custom", "--yes", "--json")
        self.assertFalse((self.plugins / "com.example.custom").exists())
        doc = self.run_json("backup", "restore", archive, "--dry-run", "--json")
        self.assertTrue(doc["data"]["dryRun"])
        self.assertFalse((self.plugins / "com.example.custom").exists())
        doc = self.run_json("backup", "restore", archive, "--yes", "--json")
        self.assertTrue((self.plugins / "com.example.custom" / "notes.txt").exists())
        self.assertEqual((self.plugins / "com.example.custom" / "notes.txt").read_text(), "restore me\n")
        self.assertEqual((self.plugins / "com.example.custom" / "nested" / "file.txt").read_text(), "hello")
        events = self.history_events()
        self.assertEqual(events[0]["action"], "restored")
        self.assertEqual(events[0]["status"], "success")
        self.assertEqual(events[0]["backupArchive"], archive)

        # Refuses to overwrite an existing plugin path.
        doc = self.run_json("backup", "restore", archive, "--yes", "--json", expect=2)
        self.assertFalse(doc["ok"])

        # Corrupt archives are exit 3; a missing archive is an invalid argument (exit 2).
        corrupt = self.root / "com.example.custom-20260101T000000Z.tar.xz"
        corrupt.write_text("not an archive")
        doc = self.run_json("backup", "restore", str(corrupt), "--yes", "--json", expect=3)
        self.assertEqual(doc["error"]["code"], "corrupt_archive")
        doc = self.run_json("backup", "restore", str(self.root / "com.example.custom-20260101T000001Z.tar.xz"),
                            "--yes", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "archive_not_found")

    def test_seven_zip_fallback_when_xz_is_unavailable(self):
        self.make_plugin("com.example.sevenzip", name="Seven Zip Fallback", enabled=False,
                         extra_files={"data.txt": "compress me\n" * 200})
        bin_dir = self.root / "bin-no-xz"
        bin_dir.mkdir()
        for tool in ("tar", "7z", "git", "sh", "bash", "rm", "python3"):
            found = shutil.which(tool)
            if found:
                (bin_dir / tool).symlink_to(found)
        env = {"PATH": str(bin_dir)}
        proc = self.run_cli("delete", "com.example.sevenzip", "--yes", "--json", extra_env=env)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        doc = json.loads(proc.stdout)
        data = doc["data"]
        archive = data.get("backupArchive") or data.get("archivePath") or data.get("backup", {}).get("archivePath")
        self.assertTrue(archive and archive.endswith(".7z"), data)
        self.assertGreater(Path(archive).stat().st_size, 0)
        text = json.dumps(data)
        self.assertIn("-mx=9", text)
        self.assertIn("lzma2", text.lower())
        listing = subprocess.run([shutil.which("7z"), "l", "-bd", archive], capture_output=True, text=True)
        self.assertEqual(listing.returncode, 0, listing.stderr)
        self.assertIn("com.example.sevenzip", listing.stdout)
        self.assertFalse((self.plugins / "com.example.sevenzip").exists())

    def test_origin_override_and_clear(self):
        doc = self.run_json("origin", "set", "acme.weather", "custom", "--dry-run", "--json")
        self.assertTrue(doc["data"]["dryRun"])
        self.assertFalse((self.data / "origins.json").exists())

        doc = self.run_json("origin", "set", "acme.weather", "custom", "--json")
        self.assertEqual(doc["data"].get("origin", "custom"), "custom")
        self.assertTrue((self.data / "origins.json").exists())
        doc = self.run_json("status", "acme.weather", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "custom")
        self.assertEqual(record["originReason"], "explicit_override")

        doc = self.run_json("origin", "set", "bad/id", "custom", "--json", expect=2)
        self.assertEqual(doc["error"]["code"], "invalid_plugin_id")

        doc = self.run_json("origin", "clear", "acme.weather", "--json")
        doc = self.run_json("status", "acme.weather", "--json")
        record = doc["data"].get("record", doc["data"])
        self.assertEqual(record["origin"], "official")

    def test_lock_contention_returns_exit4(self):
        marker = self.root / "add-started"
        env = self.env.copy()
        env["FAKE_OMARCHY_SLEEP_ADD"] = "2.5"
        env["FAKE_OMARCHY_MARKER"] = str(marker)
        first = subprocess.Popen(
            [BINARY, "enable", "acme.weather", "--yes", "--json"],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        try:
            deadline = time.time() + 20
            while not marker.exists() and time.time() < deadline:
                if first.poll() is not None:
                    break
                time.sleep(0.05)
            self.assertTrue(marker.exists(), "first action never reached plugin add")
            proc = self.run_cli("origin", "set", "acme.weather", "custom", "--json",
                                extra_env={"OMARCHY_PM_LOCK_TIMEOUT_MS": "250"})
            self.assertEqual(proc.returncode, 4, proc.stdout + proc.stderr)
            doc = json.loads(proc.stdout)
            self.assertFalse(doc["ok"])
            self.assertEqual(doc["error"]["code"], "lock_busy")
        finally:
            out, err = first.communicate(timeout=60)
        self.assertEqual(first.returncode, 0, out + err)
        # History remains valid JSON after contention.
        self.assertIsInstance(self.history_events(), list)
        doc = self.run_json("history", "list", "--json")
        self.assertTrue(doc["ok"])

    def test_catalog_response_size_limit(self):
        for path in ("/oversized.json", "/oversized-stream.json"):
            url = SERVER_URL.rsplit("/", 1)[0] + path
            proc = self.run_cli("catalog", "list", "--refresh", "--json", extra_env={
                "OMARCHY_PM_CATALOG_URL": url,
                "OMARCHY_PM_CATALOG_MAX_BYTES": "1024",
            })
            self.assertEqual(proc.returncode, 4, path + "\n" + proc.stdout + proc.stderr)
            doc = json.loads(proc.stdout)
            self.assertFalse(doc["ok"])
            self.assertEqual(doc["error"]["code"], "catalog_unavailable")
            self.assertIn("exceeds the 1024 byte limit", doc["error"]["message"])

    def test_catalog_network_failure_exit4_without_cache(self):
        # Use an unreachable port and a fresh data dir; no cache exists.
        proc = self.run_cli("catalog", "list", "--refresh", "--json", extra_env={
            "OMARCHY_PM_CATALOG_URL": "http://127.0.0.1:1/catalog.json",
            "OMARCHY_PM_NETWORK_TIMEOUT_MS": "1500",
        })
        self.assertEqual(proc.returncode, 4, proc.stdout + proc.stderr)
        doc = json.loads(proc.stdout)
        self.assertFalse(doc["ok"])
        self.assertTrue(doc["error"]["code"])


if __name__ == "__main__":
    # CTest passes the binary under test as the first argument.
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["OMARCHY_PM_BIN"] = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
