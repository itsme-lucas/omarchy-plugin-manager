#include "localplugins.h"

#include "commandrunner.h"
#include "jsonstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace opm {

namespace {

void readManifestFile(const QString &manifestPath, const QString &dirForError, LocalPlugin *plugin,
                      QString *error)
{
    const JsonReadResult read = readJsonFile(manifestPath);
    if (!read.ok) {
        if (error)
            *error = read.error;
        return;
    }
    if (!read.doc.isObject()) {
        if (error)
            *error = QStringLiteral("manifest is not a JSON object: %1").arg(manifestPath);
        return;
    }
    const QJsonObject o = read.doc.object();
    plugin->manifestValid = true;
    plugin->manifestPath = manifestPath;
    const QString manifestId = o.value("id").toString().trimmed();
    if (manifestId.isEmpty())
        plugin->name = o.value("name").toString();
    else {
        plugin->id = manifestId;
        plugin->name = o.value("name").toString();
    }
    if (plugin->name.isEmpty())
        plugin->name = plugin->id;
    plugin->description = o.value("description").toString();
    plugin->version = o.value("version").toString();
    plugin->author = o.value("author").toString();
    plugin->license = o.value("license").toString();
    QString homepage = o.value("homepage").toString();
    if (homepage.isEmpty())
        homepage = o.value("repository").toString();
    if (homepage.isEmpty())
        homepage = o.value("repo").toString();
    plugin->homepage = homepage;
    const QJsonArray kinds = o.value("kinds").toArray();
    QStringList list;
    for (const QJsonValue &v : kinds)
        if (v.isString() && !v.toString().isEmpty())
            list << v.toString();
    if (!list.isEmpty())
        plugin->kinds = list;
    Q_UNUSED(dirForError);
}

} // namespace

bool LocalScanner::readManifest(const QString &dirPath, LocalPlugin *plugin, QString *error)
{
    const QString manifestPath = dirPath + "/manifest.json";
    if (!QFileInfo::exists(manifestPath)) {
        if (error)
            *error = QStringLiteral("missing manifest.json in %1").arg(dirPath);
        return false;
    }
    readManifestFile(manifestPath, dirPath, plugin, error);
    return plugin->manifestValid;
}

QString LocalScanner::readGitRemote(const QString &pluginDir)
{
    const QString dotGit = pluginDir + "/.git";
    const QFileInfo dotGitInfo(dotGit);
    QString configPath;
    if (dotGitInfo.isDir()) {
        configPath = dotGit + "/config";
    } else if (dotGitInfo.isFile()) {
        QFile file(dotGit);
        if (file.open(QIODevice::ReadOnly)) {
            const QString first = QString::fromUtf8(file.readLine()).trimmed();
            if (first.startsWith("gitdir:")) {
                QString gitDir = first.mid(7).trimmed();
                if (!gitDir.startsWith('/'))
                    gitDir = QDir(pluginDir).absoluteFilePath(gitDir);
                configPath = QDir::cleanPath(gitDir) + "/config";
                if (!QFileInfo::exists(configPath)) {
                    QFile commonFile(QDir::cleanPath(gitDir) + "/commondir");
                    if (commonFile.open(QIODevice::ReadOnly)) {
                        QString common = QString::fromUtf8(commonFile.readLine()).trimmed();
                        if (!common.startsWith('/'))
                            common = QDir(QDir::cleanPath(gitDir)).absoluteFilePath(common);
                        configPath = QDir::cleanPath(common) + "/config";
                    }
                }
            }
        }
    }
    if (configPath.isEmpty())
        return {};
    QFile config(configPath);
    if (!config.open(QIODevice::ReadOnly))
        return {};
    bool inOrigin = false;
    while (!config.atEnd()) {
        QString line = QString::fromUtf8(config.readLine()).trimmed();
        if (line.startsWith('[')) {
            const QString lower = line.toLower();
            inOrigin = lower == "[remote \"origin\"]" || lower == "[remote 'origin']" || lower == "[remote.origin]";
            continue;
        }
        if (!inOrigin || line.startsWith('#') || line.startsWith(';'))
            continue;
        const int eq = line.indexOf('=');
        if (eq < 0)
            continue;
        const QString key = line.left(eq).trimmed().toLower();
        if (key != "url")
            continue;
        QString value = line.mid(eq + 1).trimmed();
        if (value.size() >= 2 && ((value.startsWith('"') && value.endsWith('"'))
                                  || (value.startsWith('\'') && value.endsWith('\''))))
            value = value.mid(1, value.size() - 2);
        if (!value.isEmpty())
            return value;
    }
    return {};
}

QString LocalScanner::deriveKindLabel(const QStringList &kinds)
{
    if (kinds.isEmpty())
        return {};
    static const QMap<QString, QString> labels{
        {"bar", "Bar"},
        {"bar-widget", "Bar widget"},
        {"menu", "Menu"},
        {"overlay", "Overlay"},
        {"panel", "Panel"},
        {"service", "Service"},
    };
    QStringList out;
    for (const QString &k : kinds)
        out << labels.value(k, k);
    return out.join(" + ");
}

LocalScanResult LocalScanner::scan(CommandLogs *logs) const
{
    LocalScanResult result;
    const QString pluginsDir = m_config.pluginsDir;

    // 1. Everything on disk under the user plugins directory (dirs and symlinks).
    QDir dir(pluginsDir);
    if (dir.exists()) {
        const QFileInfoList entries = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot
                                                             | QDir::System | QDir::Hidden,
                                                         QDir::Name);
        for (const QFileInfo &info : entries) {
            const QString entryName = info.fileName();
            if (entryName.startsWith('.'))
                continue;
            const bool isSymlink = info.isSymLink();
            if (!isSymlink && !info.isDir())
                continue;
            LocalPlugin plugin;
            plugin.dirName = entryName;
            plugin.path = info.absoluteFilePath();
            plugin.inPluginsDir = true;
            plugin.isSymlink = isSymlink;
            if (isSymlink)
                plugin.symlinkTarget = info.symLinkTarget();
            plugin.id = entryName;
            plugin.name = entryName;
            QString manifestError;
            readManifest(plugin.path, &plugin, &manifestError);
            if (plugin.id.isEmpty())
                plugin.id = entryName;
            if (!isSymlink && QFileInfo::exists(plugin.path + "/.git")) {
                plugin.hasGit = true;
                plugin.gitRemote = readGitRemote(plugin.path);
            }
            if (!result.byId.contains(plugin.id)) {
                result.byId.insert(plugin.id, plugin);
            } else {
                result.warnings << QStringLiteral("duplicate_local_plugin_id: %1 (%2)")
                                       .arg(plugin.id, plugin.path);
            }
        }
    }

    // 2. Live discovery from the shell via omarchy plugin list --json.
    const CommandResult listRes = CommandRunner::run("list_plugins", m_config.omarchyBin,
                                                     {"plugin", "list", "--json"}, logs, 30000);
    if (!listRes.ok()) {
        result.discoveryOk = false;
        QString detail = listRes.error;
        if (!listRes.stderrText.trimmed().isEmpty())
            detail = listRes.stderrText.trimmed();
        result.warnings << QStringLiteral("plugin_discovery_failed: %1 (exit %2): %3")
                               .arg(m_config.omarchyBin.isEmpty() ? QStringLiteral("omarchy") : m_config.omarchyBin)
                               .arg(listRes.exitCode)
                               .arg(detail);
    } else {
        const QJsonDocument doc = QJsonDocument::fromJson(listRes.stdoutText.toUtf8());
        if (!doc.isArray()) {
            result.discoveryOk = false;
            result.warnings << QStringLiteral("plugin_discovery_failed: omarchy plugin list --json did not return a JSON array");
        } else {
            const QJsonArray arr = doc.array();
            for (const QJsonValue &v : arr) {
                if (!v.isObject())
                    continue;
                const QJsonObject o = v.toObject();
                const QString id = o.value("id").toString().trimmed();
                if (id.isEmpty())
                    continue;
                const bool knownOnDisk = result.byId.contains(id);
                LocalPlugin plugin = result.byId.value(id);
                if (!knownOnDisk) {
                    plugin.id = id;
                    plugin.name = o.value("name").toString();
                    if (plugin.name.isEmpty())
                        plugin.name = id;
                } else {
                    const QString listedName = o.value("name").toString();
                    if (!listedName.isEmpty() && (plugin.name.isEmpty() || plugin.name == id))
                        plugin.name = listedName;
                }
                plugin.discovered = true;
                plugin.enabled = o.value("enabled").toBool();
                plugin.active = o.value("active").toBool();
                plugin.canDisable = o.value("canDisable").toBool();
                plugin.firstParty = o.value("firstParty").toBool();
                plugin.clonedFrom = o.value("clonedFrom").toString();
                const QJsonArray kinds = o.value("kinds").toArray();
                QStringList list;
                for (const QJsonValue &kv : kinds)
                    if (kv.isString() && !kv.toString().isEmpty())
                        list << kv.toString();
                if (!list.isEmpty())
                    plugin.kinds = list;
                if (!result.byId.contains(id))
                    result.byId.insert(id, plugin);
                else
                    result.byId[id] = plugin;
            }
        }
    }

    // 3. Discovered plugins that are not under the plugins directory (mostly
    // first-party built-ins): ask omarchy plugin catalog where they live.
    bool needLocations = false;
    for (auto it = result.byId.constBegin(); it != result.byId.constEnd(); ++it) {
        if (it.value().discovered && !it.value().inPluginsDir && it.value().path.isEmpty()) {
            needLocations = true;
            break;
        }
    }
    if (needLocations) {
        const CommandResult catRes = CommandRunner::run("plugin_catalog", m_config.omarchyBin,
                                                        {"plugin", "catalog"}, logs, 30000);
        if (catRes.ok()) {
            const QJsonDocument doc = QJsonDocument::fromJson(catRes.stdoutText.toUtf8());
            if (doc.isArray()) {
                for (const QJsonValue &v : doc.array()) {
                    if (!v.isObject())
                        continue;
                    const QJsonObject o = v.toObject();
                    const QString id = o.value("id").toString().trimmed();
                    if (id.isEmpty() || !result.byId.contains(id))
                        continue;
                    LocalPlugin &plugin = result.byId[id];
                    if (!plugin.inPluginsDir) {
                        const QString sourceDir = o.value("sourceDir").toString();
                        QString manifestPath = o.value("manifestPath").toString();
                        if (!sourceDir.isEmpty())
                            plugin.path = QDir::cleanPath(sourceDir);
                        if (!manifestPath.isEmpty()) {
                            readManifestFile(manifestPath, sourceDir, &plugin, nullptr);
                            // readManifestFile may replace id/name; keep map key stable.
                            plugin.id = id;
                            if (plugin.name.isEmpty())
                                plugin.name = o.value("name").toString();
                        } else if (!sourceDir.isEmpty()) {
                            QString ignored;
                            readManifest(sourceDir, &plugin, &ignored);
                            plugin.id = id;
                            if (plugin.name.isEmpty())
                                plugin.name = o.value("name").toString();
                        }
                        if (o.value("firstParty").toBool())
                            plugin.firstParty = true;
                        if (plugin.name.isEmpty())
                            plugin.name = id;
                        plugin.path = plugin.path.isEmpty() ? sourceDir : plugin.path;
                    }
                }
            }
        }
        // Failure to look up built-in locations is not fatal: plugin discovery
        // still works and the command + exit code are in the logs.
    }

    return result;
}

} // namespace opm
