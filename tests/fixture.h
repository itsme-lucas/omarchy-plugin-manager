// Shared test fixture helpers. Everything here works only in temporary
// directories and never touches the real Omarchy configuration.
#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>
#include <QStringList>

namespace fixture {

inline bool writeFile(const QString &path, const QByteArray &data, bool executable = false)
{
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath()))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (file.write(data) != data.size())
        return false;
    file.close();
    if (executable) {
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                        | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                        | QFileDevice::ReadOther | QFileDevice::ExeOther);
    }
    return true;
}

inline QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll());
}

inline QJsonObject readJson(const QString &path)
{
    return QJsonDocument::fromJson(readFile(path).toUtf8()).object();
}

inline bool writeJson(const QString &path, const QJsonObject &object)
{
    return writeFile(path, QJsonDocument(object).toJson(QJsonDocument::Compact));
}

inline QJsonObject manifestObject(const QString &id, const QString &name, const QString &version,
                                  const QStringList &kinds = {QStringLiteral("bar-widget")},
                                  const QString &description = {}, const QString &author = QStringLiteral("Tester"))
{
    QJsonObject manifest;
    manifest.insert("schemaVersion", 1);
    manifest.insert("id", id);
    manifest.insert("name", name.isEmpty() ? id : name);
    manifest.insert("version", version);
    manifest.insert("author", author);
    manifest.insert("description", description.isEmpty() ? QStringLiteral("Fixture plugin ") + id : description);
    manifest.insert("license", "MIT");
    QJsonArray kindArray;
    for (const QString &kind : kinds)
        kindArray.append(kind);
    manifest.insert("kinds", kindArray);
    manifest.insert("entryPoints", QJsonObject{{"barWidget", "BarWidget.qml"}});
    return manifest;
}

// Creates <pluginsDir>/<id>/manifest.json and optionally a .git/config with
// an origin remote (written directly so tests need no git binary).
inline bool makeLocalPlugin(const QString &pluginsDir, const QString &id, const QString &name,
                            const QString &version, const QStringList &kinds = {QStringLiteral("bar-widget")},
                            const QString &gitRemote = {}, const QString &description = {})
{
    const QString dir = pluginsDir + "/" + id;
    if (!writeFile(dir + "/manifest.json",
                   QJsonDocument(manifestObject(id, name, version, kinds, description)).toJson()))
        return false;
    if (!writeFile(dir + "/BarWidget.qml", QByteArray("// fixture for ") + id.toUtf8() + "\n"))
        return false;
    if (!gitRemote.isEmpty()) {
        if (!writeFile(dir + "/.git/config",
                       QByteArray("[core]\n\trepositoryformatversion = 0\n\n[remote \"origin\"]\n\turl = ")
                           + gitRemote.toUtf8() + "\n"))
            return false;
    }
    return true;
}

inline QJsonObject statePlugin(const QString &name, bool enabled, bool firstParty = false,
                               const QStringList &kinds = {QStringLiteral("bar-widget")})
{
    QJsonArray kindArray;
    for (const QString &kind : kinds)
        kindArray.append(kind);
    QJsonObject info;
    info.insert("name", name);
    info.insert("kinds", kindArray);
    info.insert("enabled", enabled);
    info.insert("active", enabled);
    info.insert("canDisable", true);
    info.insert("firstParty", firstParty);
    info.insert("clonedFrom", "");
    return info;
}

inline bool addStatePlugin(const QString &stateFile, const QString &id, const QJsonObject &info)
{
    QJsonObject state = readJson(stateFile);
    QJsonObject plugins = state.value("plugins").toObject();
    plugins.insert(id, info);
    state.insert("plugins", plugins);
    if (!state.contains("calls"))
        state.insert("calls", QJsonArray());
    return writeJson(stateFile, state);
}

inline bool writeInitialState(const QString &stateFile)
{
    return writeJson(stateFile, QJsonObject{{"plugins", QJsonObject()}, {"calls", QJsonArray()}});
}

inline QString fakeOmarchyScript()
{
    return QStringLiteral(R"PY(#!/usr/bin/python3
import json
import os
import pathlib
import shutil
import sys

state_path = pathlib.Path(os.environ["FAKE_OMARCHY_STATE"])
plugins_dir = pathlib.Path(os.environ["OMARCHY_PM_PLUGINS_DIR"])
args = sys.argv[1:]


def load():
    if state_path.exists():
        try:
            data = json.loads(state_path.read_text())
        except Exception:
            data = {}
    else:
        data = {}
    data.setdefault("plugins", {})
    data.setdefault("calls", [])
    return data


def save(state):
    state_path.parent.mkdir(parents=True, exist_ok=True)
    tmp = state_path.with_suffix(".tmp")
    tmp.write_text(json.dumps(state))
    os.replace(tmp, state_path)


def fail(message, code=1):
    print("fake-omarchy: " + message, file=sys.stderr)
    sys.exit(code)


state = load()
state["calls"].append(args)
save(state)

if not args or args[0] != "plugin":
    fail("unsupported command: " + " ".join(args))

cmd = args[1] if len(args) > 1 else ""
rest = args[2:]
fail_cmd = os.environ.get("FAKE_OMARCHY_FAIL", "").strip()
if fail_cmd and (fail_cmd == cmd or fail_cmd == "plugin " + cmd):
    fail("simulated %s failure" % cmd)

if cmd == "list":
    out = []
    for pid, info in sorted(state.get("plugins", {}).items()):
        out.append({
            "id": pid,
            "name": info.get("name", pid),
            "kinds": info.get("kinds", []),
            "enabled": bool(info.get("enabled", False)),
            "active": bool(info.get("active", False)),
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
            manifest = entry / "manifest.json"
            if not manifest.is_file():
                continue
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
        info = {"name": pid, "kinds": [], "enabled": False, "active": False,
                "canDisable": True, "firstParty": False, "clonedFrom": ""}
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
    if not url.startswith(("https://", "http://", "ssh://", "git@")):
        fail("refusing unsafe url")
    tail = url.rstrip("/").split("/")[-1]
    if ":" in tail:
        tail = tail.split(":")[-1]
    pid = tail[:-4] if tail.endswith(".git") else tail
    target = plugins_dir / pid
    if target.exists() or target.is_symlink():
        fail("plugin '%s' is already installed" % pid)
    target.mkdir(parents=True)
    manifest = {
        "schemaVersion": 1,
        "id": pid,
        "name": pid,
        "version": "1.2.3",
        "author": "Acme",
        "description": "Installed from the fixture catalog",
        "license": "MIT",
        "kinds": ["bar-widget"],
        "entryPoints": {"barWidget": "BarWidget.qml"},
    }
    (target / "manifest.json").write_text(json.dumps(manifest))
    (target / "BarWidget.qml").write_text("// installed fixture\n")
    (target / ".git").mkdir()
    (target / ".git" / "config").write_text("[remote \"origin\"]\n\turl = %s\n" % url)
    state.setdefault("plugins", {})[pid] = {
        "name": pid,
        "kinds": ["bar-widget"],
        "enabled": "--enable" in rest,
        "active": False,
        "canDisable": True,
        "firstParty": False,
        "clonedFrom": "",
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
    state.setdefault("plugins", {}).pop(pid, None)
    save(state)
    print("Removed " + pid)
    sys.exit(0)

fail("unsupported plugin command: " + cmd)
)PY");
}

inline QString fakeShellScript()
{
    return QStringLiteral("#!/bin/sh\necho \"fake-omarchy-shell $*\"\nexit 0\n");
}

} // namespace fixture
