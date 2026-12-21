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
    return QStringLiteral(
            "#!/usr/bin/python3\n"
            "import json\n"
            "import os\n"
            "import pathlib\n"
            "import shutil\n"
            "import sys\n"
            "\n"
            "state_path = pathlib.Path(os.environ[\"FAKE_OMARCHY_STATE\"])\n"
            "plugins_dir = pathlib.Path(os.environ[\"OMARCHY_PM_PLUGINS_DIR\"])\n"
            "args = sys.argv[1:]\n"
            "\n"
            "\n"
            "def load():\n"
            "    if state_path.exists():\n"
            "        try:\n"
            "            data = json.loads(state_path.read_text())\n"
            "        except Exception:\n"
            "            data = {}\n"
            "    else:\n"
            "        data = {}\n"
            "    data.setdefault(\"plugins\", {})\n"
            "    data.setdefault(\"calls\", [])\n"
            "    return data\n"
            "\n"
            "\n"
            "def save(state):\n"
            "    state_path.parent.mkdir(parents=True, exist_ok=True)\n"
            "    tmp = state_path.with_suffix(\".tmp\")\n"
            "    tmp.write_text(json.dumps(state))\n"
            "    os.replace(tmp, state_path)\n"
            "\n"
            "\n"
            "def fail(message, code=1):\n"
            "    print(\"fake-omarchy: \" + message, file=sys.stderr)\n"
            "    sys.exit(code)\n"
            "\n"
            "\n"
            "state = load()\n"
            "state[\"calls\"].append(args)\n"
            "save(state)\n"
            "\n"
            "if not args or args[0] != \"plugin\":\n"
            "    fail(\"unsupported command: \" + \" \".join(args))\n"
            "\n"
            "cmd = args[1] if len(args) > 1 else \"\"\n"
            "rest = args[2:]\n"
            "fail_cmd = os.environ.get(\"FAKE_OMARCHY_FAIL\", \"\").strip()\n"
            "if fail_cmd and (fail_cmd == cmd or fail_cmd == \"plugin \" + cmd):\n"
            "    fail(\"simulated %s failure\" % cmd)\n"
            "\n"
            "if cmd == \"list\":\n"
            "    out = []\n"
            "    for pid, info in sorted(state.get(\"plugins\", {}).items()):\n"
            "        out.append({\n"
            "            \"id\": pid,\n"
            "            \"name\": info.get(\"name\", pid),\n"
            "            \"kinds\": info.get(\"kinds\", []),\n"
            "            \"enabled\": bool(info.get(\"enabled\", False)),\n"
            "            \"active\": bool(info.get(\"active\", False)),\n"
            "            \"canDisable\": bool(info.get(\"canDisable\", True)),\n"
            "            \"firstParty\": bool(info.get(\"firstParty\", False)),\n"
            "            \"clonedFrom\": info.get(\"clonedFrom\", \"\"),\n"
            "        })\n"
            "    print(json.dumps(out))\n"
            "    sys.exit(0)\n"
            "\n"
            "if cmd == \"catalog\":\n"
            "    out = []\n"
            "    if plugins_dir.is_dir():\n"
            "        for entry in sorted(plugins_dir.iterdir()):\n"
            "            manifest = entry / \"manifest.json\"\n"
            "            if not manifest.is_file():\n"
            "                continue\n"
            "            try:\n"
            "                data = json.loads(manifest.read_text())\n"
            "            except Exception:\n"
            "                continue\n"
            "            pid = data.get(\"id\", entry.name)\n"
            "            out.append({\n"
            "                \"id\": pid,\n"
            "                \"name\": data.get(\"name\", pid),\n"
            "                \"description\": data.get(\"description\", \"\"),\n"
            "                \"kinds\": data.get(\"kinds\", []),\n"
            "                \"firstParty\": pid.startswith(\"omarchy.\"),\n"
            "                \"manifestPath\": str(manifest),\n"
            "                \"sourceDir\": str(entry),\n"
            "                \"entryPoints\": data.get(\"entryPoints\", {}),\n"
            "            })\n"
            "    print(json.dumps(out))\n"
            "    sys.exit(0)\n"
            "\n"
            "if cmd == \"enable\":\n"
            "    if not rest:\n"
            "        fail(\"plugin id is required\")\n"
            "    pid = rest[0]\n"
            "    info = state.setdefault(\"plugins\", {}).get(pid)\n"
            "    if info is None:\n"
            "        if not (plugins_dir / pid).exists():\n"
            "            fail(\"plugin '%s' is not known\" % pid)\n"
            "        info = {\"name\": pid, \"kinds\": [], \"enabled\": False, \"active\": False,\n"
            "                \"canDisable\": True, \"firstParty\": False, \"clonedFrom\": \"\"}\n"
            "        state[\"plugins\"][pid] = info\n"
            "    info[\"enabled\"] = True\n"
            "    save(state)\n"
            "    print(\"Enabled \" + pid)\n"
            "    sys.exit(0)\n"
            "\n"
            "if cmd == \"disable\":\n"
            "    if not rest:\n"
            "        fail(\"plugin id is required\")\n"
            "    pid = rest[0]\n"
            "    info = state.setdefault(\"plugins\", {}).get(pid)\n"
            "    if info is None:\n"
            "        fail(\"plugin '%s' is not known\" % pid)\n"
            "    info[\"enabled\"] = False\n"
            "    save(state)\n"
            "    print(\"Disabled \" + pid)\n"
            "    sys.exit(0)\n"
            "\n"
            "if cmd == \"add\":\n"
            "    url = next((a for a in rest if not a.startswith(\"--\")), \"\")\n"
            "    if not url.startswith((\"https://\", \"http://\", \"ssh://\", \"git@\")):\n"
            "        fail(\"refusing unsafe url\")\n"
            "    tail = url.rstrip(\"/\").split(\"/\")[-1]\n"
            "    if \":\" in tail:\n"
            "        tail = tail.split(\":\")[-1]\n"
            "    pid = tail[:-4] if tail.endswith(\".git\") else tail\n"
            "    target = plugins_dir / pid\n"
            "    if target.exists() or target.is_symlink():\n"
            "        fail(\"plugin '%s' is already installed\" % pid)\n"
            "    target.mkdir(parents=True)\n"
            "    manifest = {\n"
            "        \"schemaVersion\": 1,\n"
            "        \"id\": pid,\n"
            "        \"name\": pid,\n"
            "        \"version\": \"1.2.3\",\n"
            "        \"author\": \"Acme\",\n"
            "        \"description\": \"Installed from the fixture catalog\",\n"
            "        \"license\": \"MIT\",\n"
            "        \"kinds\": [\"bar-widget\"],\n"
            "        \"entryPoints\": {\"barWidget\": \"BarWidget.qml\"},\n"
            "    }\n"
            "    (target / \"manifest.json\").write_text(json.dumps(manifest))\n"
            "    (target / \"BarWidget.qml\").write_text(\"// installed fixture\\n\")\n"
            "    (target / \".git\").mkdir()\n"
            "    (target / \".git\" / \"config\").write_text(\"[remote \\\"origin\\\"]\\n\\turl = %s\\n\" % url)\n"
            "    state.setdefault(\"plugins\", {})[pid] = {\n"
            "        \"name\": pid,\n"
            "        \"kinds\": [\"bar-widget\"],\n"
            "        \"enabled\": \"--enable\" in rest,\n"
            "        \"active\": False,\n"
            "        \"canDisable\": True,\n"
            "        \"firstParty\": False,\n"
            "        \"clonedFrom\": \"\",\n"
            "    }\n"
            "    save(state)\n"
            "    print(\"Added %s into %s\" % (pid, target))\n"
            "    sys.exit(0)\n"
            "\n"
            "if cmd == \"remove\":\n"
            "    pid = next((a for a in rest if not a.startswith(\"--\")), \"\")\n"
            "    if not pid:\n"
            "        fail(\"plugin id is required\")\n"
            "    target = plugins_dir / pid\n"
            "    if target.is_symlink() or target.is_file():\n"
            "        target.unlink()\n"
            "    elif target.is_dir():\n"
            "        shutil.rmtree(target)\n"
            "    else:\n"
            "        fail(\"plugin '%s' is not installed\" % pid)\n"
            "    state.setdefault(\"plugins\", {}).pop(pid, None)\n"
            "    save(state)\n"
            "    print(\"Removed \" + pid)\n"
            "    sys.exit(0)\n"
            "\n"
            "fail(\"unsupported plugin command: \" + cmd)\n");
}

inline QString fakeShellScript()
{
    return QStringLiteral("#!/bin/sh\necho \"fake-omarchy-shell $*\"\nexit 0\n");
}

} // namespace fixture
