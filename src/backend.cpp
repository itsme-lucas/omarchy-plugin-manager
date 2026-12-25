#include "backend.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QSet>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace {

QString boolText(const QVariant &value)
{
    return value.toBool() ? QStringLiteral("yes") : QStringLiteral("no");
}

QString truncateForDisplay(const QString &text, int maxLength = 2400)
{
    if (text.size() <= maxLength)
        return text;
    return text.left(maxLength)
           + QStringLiteral("\n... (%1 more characters)").arg(text.size() - maxLength);
}

void addField(QVariantList &fields, const QString &label, const QVariant &value, bool mono = false)
{
    if (!value.isValid())
        return;
    QString text;
    if (value.metaType().id() == QMetaType::Bool)
        text = value.toBool() ? QStringLiteral("yes") : QStringLiteral("no");
    else
        text = value.toString();
    if (text.isEmpty())
        return;
    QVariantMap field;
    field.insert(QStringLiteral("label"), label);
    field.insert(QStringLiteral("value"), text);
    field.insert(QStringLiteral("mono"), mono);
    fields.append(field);
}

QString originFieldText(const QVariantMap &data)
{
    const QString origin = data.value(QStringLiteral("origin")).toString();
    const QString reason = data.value(QStringLiteral("originReason")).toString();
    if (origin.isEmpty())
        return {};
    if (reason.isEmpty())
        return origin;
    return QStringLiteral("%1 (%2)").arg(origin, reason);
}

QString logTextFor(const QVariantList &logs, const QStringList &warnings, const QString &errorText)
{
    QStringList lines;
    for (const QVariant &value : logs) {
        const QVariantMap log = value.toMap();
        if (log.isEmpty())
            continue;
        lines << QStringLiteral("[%1] $ %2")
                     .arg(log.value(QStringLiteral("step")).toString(),
                          log.value(QStringLiteral("command")).toString());
        const bool started = log.value(QStringLiteral("started"), true).toBool();
        if (!started) {
            lines << QStringLiteral("  not started: %1")
                         .arg(log.value(QStringLiteral("error")).toString());
        }
        lines << QStringLiteral("  exit: %1")
                     .arg(log.value(QStringLiteral("exitCode"), -1).toInt());
        const QString step = log.value(QStringLiteral("step")).toString();
        const int exitCode = log.value(QStringLiteral("exitCode"), -1).toInt();
        const bool readOnlyScan = step == QLatin1String("list_plugins")
                                  || step == QLatin1String("catalog_lookup")
                                  || step == QLatin1String("shell_plugins")
                                  || step == QLatin1String("omarchy_catalog");
        const QString stdoutText = log.value(QStringLiteral("stdout")).toString().trimmed();
        if (!stdoutText.isEmpty()) {
            // Keep the panel readable: a successful scan dumps thousands of
            // lines of discovery JSON. The full stdout stays in the action
            // logs and in the CLI's JSON envelope.
            if (readOnlyScan && exitCode == 0)
                lines << QStringLiteral("  stdout: [%1 characters of discovery JSON omitted here]")
                             .arg(stdoutText.size());
            else
                lines << QStringLiteral("  stdout: %1").arg(truncateForDisplay(stdoutText));
        }
        const QString stderrText = log.value(QStringLiteral("stderr")).toString().trimmed();
        if (!stderrText.isEmpty())
            lines << QStringLiteral("  stderr: %1").arg(truncateForDisplay(stderrText));
        if (started && !log.value(QStringLiteral("error")).toString().isEmpty())
            lines << QStringLiteral("  error: %1").arg(log.value(QStringLiteral("error")).toString());
    }
    if (lines.isEmpty())
        lines << QStringLiteral("No commands were run.");
    if (!warnings.isEmpty()) {
        lines << QString() << QStringLiteral("Warnings:");
        for (const QString &warning : warnings)
            lines << QStringLiteral("  - %1").arg(warning);
    }
    if (!errorText.trimmed().isEmpty()) {
        lines << QString() << QStringLiteral("Error: %1").arg(errorText);
    }
    return lines.join(QLatin1Char('\n'));
}

QVariantList logsFromResult(const opm::ActionResult &result)
{
    if (result.ok)
        return result.data.value(QStringLiteral("logs")).toList();
    const QJsonValue logs = result.error.details.value(QStringLiteral("logs"));
    return logs.toVariant().toList();
}

QVariantList buildPlanFields(const QString &kind, const QVariantMap &plan)
{
    QVariantList fields;
    if (kind == QLatin1String("enable")) {
        const QString mode = plan.value(QStringLiteral("mode")).toString();
        QString modeText = mode;
        if (mode == QLatin1String("install_and_enable_official"))
            modeText = QStringLiteral("install from the web, then enable");
        else if (mode == QLatin1String("enable_official_installed"))
            modeText = QStringLiteral("enable installed official plugin");
        else if (mode == QLatin1String("enable_custom_local"))
            modeText = QStringLiteral("enable custom local plugin (no web install)");
        else if (mode == QLatin1String("enable_builtin"))
            modeText = QStringLiteral("enable built-in plugin");
        addField(fields, QStringLiteral("Plugin"), plan.value(QStringLiteral("pluginName")));
        addField(fields, QStringLiteral("Plugin ID"), plan.value(QStringLiteral("pluginId")), true);
        addField(fields, QStringLiteral("Origin"), originFieldText(plan));
        addField(fields, QStringLiteral("Mode"), modeText);
        addField(fields, QStringLiteral("Version"), plan.value(QStringLiteral("version")));
        addField(fields, QStringLiteral("Installed"),
                 boolText(plan.value(QStringLiteral("installed"))));
        addField(fields, QStringLiteral("Built-in"), boolText(plan.value(QStringLiteral("builtin"))));
        addField(fields, QStringLiteral("Repository"), plan.value(QStringLiteral("repo")), true);
    } else if (kind == QLatin1String("disable")) {
        addField(fields, QStringLiteral("Plugin"), plan.value(QStringLiteral("pluginName")));
        addField(fields, QStringLiteral("Plugin ID"), plan.value(QStringLiteral("pluginId")), true);
        addField(fields, QStringLiteral("Origin"), originFieldText(plan));
        addField(fields, QStringLiteral("Enabled now"), boolText(plan.value(QStringLiteral("enabled"))));
        addField(fields, QStringLiteral("Built-in"), boolText(plan.value(QStringLiteral("builtin"))));
        addField(fields, QStringLiteral("Plugin path"), plan.value(QStringLiteral("path")), true);
        addField(fields, QStringLiteral("Uninstalls plugin"),
                 plan.value(QStringLiteral("uninstalls")).toBool()
                     ? QStringLiteral("yes - removes the plugin files through omarchy")
                     : QStringLiteral("no"));
        addField(fields, QStringLiteral("Files kept"),
                 plan.value(QStringLiteral("keepsFiles")).toBool() ? QStringLiteral("yes") : QStringLiteral("no"));
    } else if (kind == QLatin1String("delete")) {
        addField(fields, QStringLiteral("Plugin"), plan.value(QStringLiteral("pluginName")));
        addField(fields, QStringLiteral("Plugin ID"), plan.value(QStringLiteral("pluginId")), true);
        addField(fields, QStringLiteral("Origin"), originFieldText(plan));
        addField(fields, QStringLiteral("Version"), plan.value(QStringLiteral("version")));
        addField(fields, QStringLiteral("Deletion path"), plan.value(QStringLiteral("targetPath")), true);
        if (plan.value(QStringLiteral("isSymlink")).toBool())
            addField(fields, QStringLiteral("Symlink target"), plan.value(QStringLiteral("symlinkTarget")), true);
        addField(fields, QStringLiteral("Deletion command"), plan.value(QStringLiteral("deleteCommand")), true);
        addField(fields, QStringLiteral("Planned backup archive"),
                 plan.value(QStringLiteral("backupArchive")), true);
        addField(fields, QStringLiteral("Backup format"), plan.value(QStringLiteral("format")));
        addField(fields, QStringLiteral("Backup tools"),
                 plan.value(QStringLiteral("toolsAvailable")).toBool()
                     ? QStringLiteral("available")
                     : QStringLiteral("unavailable"));
        addField(fields, QStringLiteral("Backup tool error"), plan.value(QStringLiteral("toolError")));
        addField(fields, QStringLiteral("Archive sidecar"), plan.value(QStringLiteral("sidecarPath")), true);
    } else if (kind == QLatin1String("restore")) {
        addField(fields, QStringLiteral("Plugin"), plan.value(QStringLiteral("pluginName")));
        addField(fields, QStringLiteral("Plugin ID"), plan.value(QStringLiteral("pluginId")), true);
        addField(fields, QStringLiteral("Origin"), originFieldText(plan));
        addField(fields, QStringLiteral("Version"), plan.value(QStringLiteral("version")));
        addField(fields, QStringLiteral("Backup archive"), plan.value(QStringLiteral("archivePath")), true);
        addField(fields, QStringLiteral("Format"), plan.value(QStringLiteral("format")));
        addField(fields, QStringLiteral("Target path"), plan.value(QStringLiteral("targetPath")), true);
        addField(fields, QStringLiteral("Enable after restore"),
                 boolText(plan.value(QStringLiteral("enableAfter"))));
    }
    return fields;
}

QVariantList buildResultFields(const QString &kind, const QVariantMap &data)
{
    QVariantList fields;
    addField(fields, QStringLiteral("Plugin"), data.value(QStringLiteral("pluginName")));
    addField(fields, QStringLiteral("Plugin ID"), data.value(QStringLiteral("pluginId")), true);
    addField(fields, QStringLiteral("Origin"), data.value(QStringLiteral("origin")));
    addField(fields, QStringLiteral("Version"), data.value(QStringLiteral("version")));
    if (kind == QLatin1String("enable")) {
        addField(fields, QStringLiteral("Mode"), data.value(QStringLiteral("mode")));
        if (data.contains(QStringLiteral("installedNow")))
            addField(fields, QStringLiteral("Installed from web"),
                     boolText(data.value(QStringLiteral("installedNow"))));
        addField(fields, QStringLiteral("State"), data.value(QStringLiteral("state")));
    } else if (kind == QLatin1String("disable")) {
        addField(fields, QStringLiteral("Mode"), data.value(QStringLiteral("mode")));
        addField(fields, QStringLiteral("Removed from disk"), boolText(data.value(QStringLiteral("removed"))));
        addField(fields, QStringLiteral("Files kept"), boolText(data.value(QStringLiteral("filesKept"))));
        addField(fields, QStringLiteral("Plugin path"), data.value(QStringLiteral("path")), true);
        addField(fields, QStringLiteral("State"), data.value(QStringLiteral("state")));
    } else if (kind == QLatin1String("delete")) {
        addField(fields, QStringLiteral("Backup archive"), data.value(QStringLiteral("backupArchive")), true);
        addField(fields, QStringLiteral("Backup format"), data.value(QStringLiteral("format")));
        addField(fields, QStringLiteral("Deleted path"), data.value(QStringLiteral("targetPath")), true);
        addField(fields, QStringLiteral("Deleted"), boolText(data.value(QStringLiteral("deleted"))));
    } else if (kind == QLatin1String("backup_create")) {
        addField(fields, QStringLiteral("Backup archive"), data.value(QStringLiteral("backupArchive")), true);
        addField(fields, QStringLiteral("Backup format"), data.value(QStringLiteral("format")));
        addField(fields, QStringLiteral("Archive sidecar"), data.value(QStringLiteral("sidecarPath")), true);
        addField(fields, QStringLiteral("Plugin"), data.value(QStringLiteral("pluginName")));
        addField(fields, QStringLiteral("Version"), data.value(QStringLiteral("version")));
    } else if (kind == QLatin1String("restore")) {
        addField(fields, QStringLiteral("Restored from"), data.value(QStringLiteral("archivePath")), true);
        addField(fields, QStringLiteral("Format"), data.value(QStringLiteral("format")));
        addField(fields, QStringLiteral("Restored to"), data.value(QStringLiteral("targetPath")), true);
        addField(fields, QStringLiteral("Restored"), boolText(data.value(QStringLiteral("restored"))));
        addField(fields, QStringLiteral("Enabled"), boolText(data.value(QStringLiteral("enabled"))));
        addField(fields, QStringLiteral("State"), data.value(QStringLiteral("state")));
    }
    return fields;
}

QVariantList buildErrorFields(const QVariantMap &details)
{
    QVariantList fields;
    struct Entry {
        const char *key;
        const char *label;
        bool mono;
    };
    static const Entry entries[] = {
        {"pluginName", "Plugin", false},
        {"pluginId", "Plugin ID", true},
        {"origin", "Origin", false},
        {"originReason", "Origin reason", false},
        {"version", "Version", false},
        {"mode", "Mode", false},
        {"path", "Plugin path", true},
        {"targetPath", "Target path", true},
        {"deleteCommand", "Deletion command", true},
        {"backupArchive", "Backup archive", true},
        {"plannedBackupPath", "Planned backup", true},
        {"archivePath", "Archive path", true},
        {"archive", "Archive", true},
        {"resolved", "Resolved path", true},
        {"format", "Format", false},
        {"backupFormat", "Backup format", false},
        {"sidecarPath", "Archive sidecar", true},
        {"repo", "Repository", true},
        {"installUrl", "Install URL", true},
        {"failureOutput", "Command output", true},
        {"reason", "Reason", false},
        {"toolError", "Backup tool error", false},
        {"archiveRestored", "Archive restored", false},
        {"installed", "Installed", false},
        {"enabled", "Enabled", false},
        {"state", "State", false},
        {"lockPath", "Lock file", true},
        {"backupDir", "Backup directory", true},
        {"pluginsDir", "Plugins directory", true},
    };
    for (const Entry &entry : entries) {
        const QString key = QString::fromLatin1(entry.key);
        if (!details.contains(key))
            continue;
        const QVariant value = details.value(key);
        addField(fields, QString::fromLatin1(entry.label), value, entry.mono);
    }
    return fields;
}

QString actionTitle(const QString &kind)
{
    if (kind == QLatin1String("enable"))
        return QStringLiteral("Plugin enabled");
    if (kind == QLatin1String("disable"))
        return QStringLiteral("Plugin disabled");
    if (kind == QLatin1String("delete"))
        return QStringLiteral("Backup created and plugin deleted");
    if (kind == QLatin1String("backup_create"))
        return QStringLiteral("Backup created");
    if (kind == QLatin1String("restore"))
        return QStringLiteral("Plugin restored");
    return QStringLiteral("Action complete");
}

QString actionFailureTitle(const QString &kind)
{
    if (kind == QLatin1String("enable"))
        return QStringLiteral("Could not enable plugin");
    if (kind == QLatin1String("disable"))
        return QStringLiteral("Could not disable plugin");
    if (kind == QLatin1String("delete"))
        return QStringLiteral("Could not delete plugin");
    if (kind == QLatin1String("backup_create"))
        return QStringLiteral("Could not back up plugin");
    if (kind == QLatin1String("restore"))
        return QStringLiteral("Could not restore plugin");
    return QStringLiteral("Action failed");
}

QString successMessage(const QString &kind, const QVariantMap &data)
{
    const QString name = data.value(QStringLiteral("pluginName")).toString();
    const QString archive = data.value(QStringLiteral("backupArchive")).toString();
    if (kind == QLatin1String("enable")) {
        if (data.value(QStringLiteral("installedNow")).toBool())
            return QStringLiteral("Plugin '%1' was installed and enabled.").arg(name);
        return QStringLiteral("Plugin '%1' is now enabled.").arg(name);
    }
    if (kind == QLatin1String("disable")) {
        if (data.value(QStringLiteral("removed")).toBool())
            return QStringLiteral("Plugin '%1' was disabled and uninstalled.").arg(name);
        return QStringLiteral("Plugin '%1' is now disabled; its files were kept.").arg(name);
    }
    if (kind == QLatin1String("delete")) {
        return QStringLiteral("Plugin '%1' was backed up to %2 and deleted.").arg(name, archive);
    }
    if (kind == QLatin1String("backup_create")) {
        return QStringLiteral("Backup of plugin '%1' was created at %2.").arg(name, archive);
    }
    if (kind == QLatin1String("restore")) {
        if (data.value(QStringLiteral("enabled")).toBool())
            return QStringLiteral("Plugin '%1' was restored from %2 and enabled.")
                .arg(name, data.value(QStringLiteral("archivePath")).toString());
        return QStringLiteral("Plugin '%1' was restored from %2.")
            .arg(name, data.value(QStringLiteral("archivePath")).toString());
    }
    return {};
}

QString idempotentMessage(const QString &kind, const QVariantMap &data)
{
    const QString name = data.value(QStringLiteral("pluginName")).toString();
    const QString id = data.value(QStringLiteral("pluginId")).toString();
    if (kind == QLatin1String("enable") && data.value(QStringLiteral("alreadyEnabled")).toBool())
        return QStringLiteral("Plugin '%1' is already enabled.").arg(name.isEmpty() ? id : name);
    if (kind == QLatin1String("disable") && data.value(QStringLiteral("installed")).toBool())
        return QStringLiteral("Plugin '%1' is already disabled.").arg(name.isEmpty() ? id : name);
    if (kind == QLatin1String("disable"))
        return QStringLiteral("Plugin '%1' is not installed; nothing to disable.").arg(name.isEmpty() ? id : name);
    return QStringLiteral("Nothing to change for plugin '%1'.").arg(name.isEmpty() ? id : name);
}

} // namespace

// ---------------------------------------------------------------------------
// PluginListModel
// ---------------------------------------------------------------------------

PluginListModel::PluginListModel(QObject *parent) : QAbstractListModel(parent) {}

int PluginListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_records.size();
}

QHash<int, QByteArray> PluginListModel::roleNames() const
{
    return {
        {IdRole, "id"},
        {NameRole, "name"},
        {VersionRole, "version"},
        {CatalogVersionRole, "catalogVersion"},
        {DescriptionRole, "description"},
        {AuthorRole, "author"},
        {RepoRole, "repo"},
        {KindRole, "kind"},
        {KindsRole, "kinds"},
        {CategoryRole, "category"},
        {OriginRole, "origin"},
        {OriginReasonRole, "originReason"},
        {InstalledRole, "installed"},
        {EnabledRole, "enabled"},
        {ActiveRole, "active"},
        {StateRole, "state"},
        {LocalRole, "local"},
        {PathRole, "path"},
        {IsSymlinkRole, "isSymlink"},
        {SymlinkTargetRole, "symlinkTarget"},
        {GitRemoteRole, "gitRemote"},
        {BuiltinRole, "builtin"},
        {IsProtectedRole, "isProtected"},
        {CanDisableRole, "canDisable"},
        {InstallAvailableRole, "installAvailable"},
        {InstallCommandRole, "installCommand"},
        {StarsRole, "stars"},
        {UpdatedAtRole, "updatedAt"},
        {CatalogListedRole, "catalogListed"},
        {SourceTypeRole, "sourceType"},
        {ManifestPathRole, "manifestPath"},
        {TagsRole, "tags"},
        {LicenseRole, "license"},
        {InstallUrlRole, "installUrl"},
        {DiscoveredRole, "discovered"},
        {ClonedFromRole, "clonedFrom"},
    };
}

QVariant PluginListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_records.size())
        return {};
    const opm::PluginRecord &r = m_records.at(index.row());
    switch (role) {
    case IdRole: return r.id;
    case NameRole: return r.name;
    case VersionRole: return r.version;
    case CatalogVersionRole: return r.catalogVersion;
    case DescriptionRole: return r.description;
    case AuthorRole: return r.author;
    case RepoRole: return r.repo;
    case KindRole: return r.kind;
    case KindsRole: return r.kinds;
    case CategoryRole: return r.category;
    case OriginRole: return r.origin;
    case OriginReasonRole: return r.originReason;
    case InstalledRole: return r.installed;
    case EnabledRole: return r.enabled;
    case ActiveRole: return r.active;
    case StateRole: return r.state;
    case LocalRole: return r.local;
    case PathRole: return r.path;
    case IsSymlinkRole: return r.isSymlink;
    case SymlinkTargetRole: return r.symlinkTarget;
    case GitRemoteRole: return r.gitRemote;
    case BuiltinRole: return r.builtin;
    case IsProtectedRole: return r.isProtected;
    case CanDisableRole: return r.canDisable;
    case InstallAvailableRole: return r.installAvailable;
    case InstallCommandRole: return r.installCommand;
    case StarsRole: return r.stars;
    case UpdatedAtRole: return r.updatedAt;
    case CatalogListedRole: return r.catalogListed;
    case SourceTypeRole: return r.sourceType;
    case ManifestPathRole: return r.manifestPath;
    case TagsRole: return r.tags;
    case LicenseRole: return r.license;
    case InstallUrlRole: return r.installUrl;
    case DiscoveredRole: return r.discovered;
    case ClonedFromRole: return r.clonedFrom;
    default: return {};
    }
}

void PluginListModel::setRecords(const QVector<opm::PluginRecord> &records)
{
    beginResetModel();
    m_records = records;
    endResetModel();
}

// ---------------------------------------------------------------------------
// Backend
// ---------------------------------------------------------------------------

namespace {

struct LoadOutcome {
    opm::MergedState state;
    QVariantList history;
    int version = 0;
    bool quick = false;
};

struct ActionOutcome {
    QString kind;
    QString pluginId;
    QString archivePath;
    bool enableAfter = false;
    bool confirmed = false;
    bool executed = false;
    bool haveState = false;
    opm::ActionResult result;
    opm::MergedState state;
    QVariantList history;
};

LoadOutcome loadSnapshot(const opm::Config &config, const opm::LoadOptions &options, int version, bool quick)
{
    LoadOutcome out;
    out.version = version;
    out.quick = quick;
    opm::Engine engine(config);
    out.state = engine.loadState(options);
    const opm::ActionResult hist = engine.historyList(0);
    if (hist.ok)
        out.history = hist.data.value(QStringLiteral("events")).toList();
    return out;
}

} // namespace

Backend::Backend(QObject *parent)
    : QObject(parent), m_config(opm::Config::fromEnvironment())
{
    m_counts = opm::Engine::computeCounts({}).toVariantMap();
    m_statusText = QStringLiteral("Starting…");
    m_logText = QStringLiteral("No commands were run.");
}

Backend::~Backend() = default;

void Backend::reloadConfig()
{
    m_config = opm::Config::fromEnvironment();
}

void Backend::initialize()
{
    if (m_initialized)
        return;
    m_initialized = true;
    startLoad(false, true, true);
}

void Backend::refresh()
{
    if (m_refreshing || m_actionBusy)
        return;
    startLoad(true, false, false);
}

void Backend::startLoad(bool forceRefresh, bool quick, bool autoRefreshAfterQuick)
{
    if (quick) {
        if (m_loading)
            return;
        m_loading = true;
        m_statusText = QStringLiteral("Loading local plugins and cached catalog…");
    } else {
        if (m_refreshing)
            return;
        m_refreshing = true;
        m_statusText = forceRefresh ? QStringLiteral("Refreshing catalog from network…")
                                    : QStringLiteral("Refreshing catalog…");
    }
    emit busyChanged();
    emit stateChanged();

    opm::LoadOptions options;
    options.forceRefresh = forceRefresh;
    options.allowNetwork = !quick;
    options.writeCache = !quick;
    options.tolerateCatalogMissing = true;
    const int version = m_stateVersion;

    auto *watcher = new QFutureWatcher<LoadOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, quick, autoRefreshAfterQuick] {
        const LoadOutcome out = watcher->result();
        watcher->deleteLater();
        if (quick)
            m_loading = false;
        else
            m_refreshing = false;
        if (out.version == m_stateVersion)
            applySnapshot(out.state, out.history, true, true);
        emit busyChanged();
        if (quick && autoRefreshAfterQuick && out.state.ok)
            startLoad(false, false, false);
        else if (!quick)
            emit stateChanged();
    });
    watcher->setFuture(QtConcurrent::run([config = m_config, options, version, quick] {
        return loadSnapshot(config, options, version, quick);
    }));
}

void Backend::setLogs(const QVariantList &logs, const QStringList &warnings, const QString &errorText)
{
    m_logs = logs;
    m_warnings = warnings;
    m_logText = logTextFor(logs, warnings, errorText);
    emit logsChanged();
}

void Backend::applySnapshot(const opm::MergedState &state, const QVariantList &historyEvents,
                            bool updateHistory, bool updateLogs)
{
    m_records = state.records;
    m_counts = opm::Engine::computeCounts(m_records).toVariantMap();
    m_errorText = state.ok ? QString() : state.error.message;
    m_noticeText = state.ok ? state.warnings.join(QLatin1Char('\n')) : state.error.message;
    if (updateHistory) {
        m_history = historyEvents;
        emit historyChanged();
    }
    if (updateLogs) {
        const QVariantList logs = opm::logsToJson(state.logs).toVariantList();
        QStringList warnings = state.warnings;
        if (!state.ok && !state.error.message.isEmpty())
            warnings.prepend(state.error.message);
        setLogs(logs, warnings, state.ok ? QString() : state.error.message);
        if (!state.ok) {
            m_statusText = QStringLiteral("Catalog load failed");
        } else {
            const QString source = state.catalogMeta.value(QStringLiteral("source")).toString();
            const QString fetchedAt = state.catalogMeta.value(QStringLiteral("fetchedAt")).toString();
            QString status = QStringLiteral("%1 plugins").arg(m_counts.value(QStringLiteral("total")).toInt());
            if (!source.isEmpty()) {
                status += QStringLiteral(" · catalog: %1").arg(source);
                if (!fetchedAt.isEmpty())
                    status += QStringLiteral(" (%1)").arg(fetchedAt);
            }
            m_statusText = status;
        }
    }
    rebuildFiltered();
    updateSelected(m_selectedPluginId);
    emit stateChanged();
    emit selectedChanged();
}

void Backend::rebuildFiltered()
{
    QVector<opm::PluginRecord> filtered;
    filtered.reserve(m_records.size());
    for (const opm::PluginRecord &record : m_records) {
        if (!opm::Engine::recordMatchesOrigin(record, m_originFilter))
            continue;
        if (!opm::Engine::recordMatchesState(record, m_stateFilter))
            continue;
        if (!opm::Engine::recordMatchesSearch(record, m_searchText.toLower()))
            continue;
        filtered.append(record);
    }
    m_filtered = filtered;
    m_model.setRecords(m_filtered);
    emit filtersChanged();
}

void Backend::updateSelected(const QString &id)
{
    if (id.isEmpty()) {
        m_selectedPlugin = {};
        return;
    }
    for (const opm::PluginRecord &record : m_records) {
        if (record.id == id) {
            m_selectedPlugin = record.toVariantMap();
            return;
        }
    }
    m_selectedPlugin = {};
}

void Backend::setSearchText(const QString &text)
{
    if (m_searchText == text)
        return;
    m_searchText = text;
    rebuildFiltered();
}

void Backend::setOriginFilter(const QString &filter)
{
    const QString normalized = filter.trimmed().toLower();
    if (normalized != QLatin1String("all") && normalized != QLatin1String("official")
        && normalized != QLatin1String("custom"))
        return;
    if (m_originFilter == normalized)
        return;
    m_originFilter = normalized;
    rebuildFiltered();
}

void Backend::setStateFilter(const QString &filter)
{
    const QString normalized = filter.trimmed().toLower();
    static const QStringList allowed{QStringLiteral("all"), QStringLiteral("enabled"),
                                     QStringLiteral("disabled"), QStringLiteral("not_installed"),
                                     QStringLiteral("custom")};
    if (!allowed.contains(normalized))
        return;
    if (m_stateFilter == normalized)
        return;
    m_stateFilter = normalized;
    rebuildFiltered();
}

void Backend::clearFilters()
{
    m_searchText.clear();
    m_originFilter = QStringLiteral("all");
    m_stateFilter = QStringLiteral("all");
    rebuildFiltered();
}

void Backend::selectPlugin(const QString &pluginId)
{
    m_selectedPluginId = pluginId;
    updateSelected(pluginId);
    emit selectedChanged();
}

void Backend::resetDialog()
{
    m_dialogOpen = false;
    m_dialogKind.clear();
    m_dialogTitle.clear();
    m_dialogMessage.clear();
    m_dialogFields.clear();
    m_dialogWarnings.clear();
    m_dialogSteps.clear();
    m_dialogLogText.clear();
    m_dialogErrorText.clear();
    m_dialogConfirmLabel.clear();
    m_dialogHasConfirm = false;
    m_dialogArchivePath.clear();
    m_pending = Pending();
    emit dialogChanged();
}

void Backend::closeDialog()
{
    if (!m_dialogOpen)
        return;
    resetDialog();
}

bool Backend::confirmLabelFor(const QString &kind, QString *label) const
{
    if (kind == QLatin1String("enable"))
        *label = QStringLiteral("Enable");
    else if (kind == QLatin1String("disable"))
        *label = QStringLiteral("Disable");
    else if (kind == QLatin1String("delete"))
        *label = QStringLiteral("Back up & delete");
    else if (kind == QLatin1String("restore"))
        *label = m_pending.enableAfter ? QStringLiteral("Restore & enable") : QStringLiteral("Restore");
    else
        return false;
    return true;
}

void Backend::showConfirmDialog(const QVariantMap &plan, const QStringList &warnings, const Pending &pending,
                                const QVariantList &logs)
{
    m_dialogOpen = true;
    m_dialogKind = QStringLiteral("confirm");
    m_pending = pending;
    QString label = QStringLiteral("Confirm");
    confirmLabelFor(pending.kind, &label);
    m_dialogConfirmLabel = label;
    m_dialogHasConfirm = true;
    if (pending.kind == QLatin1String("enable"))
        m_dialogTitle = QStringLiteral("Confirm enabling plugin");
    else if (pending.kind == QLatin1String("disable"))
        m_dialogTitle = QStringLiteral("Confirm disabling plugin");
    else if (pending.kind == QLatin1String("delete"))
        m_dialogTitle = QStringLiteral("Confirm backup and deletion");
    else if (pending.kind == QLatin1String("restore"))
        m_dialogTitle = pending.enableAfter ? QStringLiteral("Confirm restore and enable")
                                            : QStringLiteral("Confirm restore");
    else
        m_dialogTitle = QStringLiteral("Confirm action");
    m_dialogMessage = plan.value(QStringLiteral("confirmationMessage")).toString();
    if (m_dialogMessage.isEmpty())
        m_dialogMessage = QStringLiteral("Proceed with this action?");
    m_dialogFields = buildPlanFields(pending.kind, plan);
    m_dialogWarnings = warnings;
    m_dialogSteps = plan.value(QStringLiteral("steps")).toList();
    m_dialogLogText = logTextFor(logs, {}, {});
    m_dialogErrorText.clear();
    m_dialogArchivePath = plan.value(QStringLiteral("backupArchive")).toString();
    if (m_dialogArchivePath.isEmpty())
        m_dialogArchivePath = plan.value(QStringLiteral("archivePath")).toString();
    emit dialogChanged();
}

void Backend::showResultDialog(const QString &title, const QString &message, const QVariantList &fields,
                               const QStringList &warnings, const QVariantList &steps,
                               const QVariantList &logs, const QString &archivePath)
{
    m_dialogOpen = true;
    m_dialogKind = QStringLiteral("result");
    m_dialogTitle = title;
    m_dialogMessage = message;
    m_dialogFields = fields;
    m_dialogWarnings = warnings;
    m_dialogSteps = steps;
    m_dialogLogText = logTextFor(logs, {}, {});
    m_dialogErrorText.clear();
    m_dialogConfirmLabel = QStringLiteral("Close");
    m_dialogHasConfirm = false;
    m_dialogArchivePath = archivePath;
    emit dialogChanged();
}

void Backend::showErrorDialog(const QString &title, const QString &message, const QString &errorCode,
                              const QVariantMap &details, const QStringList &warnings,
                              const QVariantList &logs)
{
    m_dialogOpen = true;
    m_dialogKind = QStringLiteral("error");
    m_dialogTitle = title;
    m_dialogMessage = message;
    m_dialogFields = buildErrorFields(details);
    m_dialogWarnings = warnings;
    m_dialogSteps = details.value(QStringLiteral("steps")).toList();
    m_dialogLogText = logTextFor(logs, {}, {});
    m_dialogErrorText = errorCode;
    m_dialogConfirmLabel = QStringLiteral("Close");
    m_dialogHasConfirm = false;
    m_dialogArchivePath = details.value(QStringLiteral("backupArchive")).toString();
    if (m_dialogArchivePath.isEmpty())
        m_dialogArchivePath = details.value(QStringLiteral("archivePath")).toString();
    emit dialogChanged();
}

void Backend::startAction(const QString &kind, const QString &pluginId, const QString &archivePath,
                          bool enableAfter, bool confirmed, const Pending &pending)
{
    if (m_actionBusy)
        return;
    m_actionBusy = true;
    if (kind == QLatin1String("enable"))
        m_statusText = QStringLiteral("Enabling plugin '%1'…").arg(pluginId);
    else if (kind == QLatin1String("disable"))
        m_statusText = QStringLiteral("Disabling plugin '%1'…").arg(pluginId);
    else if (kind == QLatin1String("delete"))
        m_statusText = QStringLiteral("Backing up and deleting plugin '%1'…").arg(pluginId);
    else if (kind == QLatin1String("backup_create"))
        m_statusText = QStringLiteral("Backing up plugin '%1'…").arg(pluginId);
    else if (kind == QLatin1String("restore"))
        m_statusText = QStringLiteral("Restoring plugin '%1'…").arg(pluginId);
    emit busyChanged();
    emit stateChanged();

    const QString plannedBackup = pending.plan.value(QStringLiteral("backupArchive")).toString();
    const bool willExecute = confirmed || kind == QLatin1String("backup_create");

    auto *watcher = new QFutureWatcher<ActionOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const ActionOutcome out = watcher->result();
        watcher->deleteLater();
        const opm::ActionResult &result = out.result;
        const QVariantList logs = logsFromResult(result);
        const QVariantMap details = result.error.details.toVariantMap();
        m_actionBusy = false;

        if (!result.ok && result.error.code == QLatin1String("confirmation_required") && !out.confirmed) {
            Pending pending;
            pending.kind = out.kind;
            pending.pluginId = out.pluginId;
            pending.archivePath = out.archivePath;
            pending.enableAfter = out.enableAfter;
            pending.plan = details;
            setLogs(logs, result.warnings, {});
            m_statusText = QStringLiteral("Waiting for confirmation: %1").arg(out.kind);
            emit busyChanged();
            emit stateChanged();
            showConfirmDialog(details, result.warnings, pending, logs);
            return;
        }

        if (out.executed && out.haveState) {
            ++m_stateVersion;
            applySnapshot(out.state, out.history, true, false);
        }
        emit busyChanged();

        if (result.ok) {
            if (out.executed) {
                const QString message = successMessage(out.kind, result.data);
                setLogs(logs, result.warnings, {});
                const QString archive = result.data.value(QStringLiteral("backupArchive")).toString().isEmpty()
                                           ? result.data.value(QStringLiteral("archivePath")).toString()
                                           : result.data.value(QStringLiteral("backupArchive")).toString();
                m_statusText = message;
                emit stateChanged();
                showResultDialog(actionTitle(out.kind), message, buildResultFields(out.kind, result.data),
                                 result.warnings, {}, logs, archive);
            } else {
                const QString message = idempotentMessage(out.kind, result.data);
                setLogs(logs, result.warnings, {});
                m_statusText = message;
                emit stateChanged();
                showResultDialog(QStringLiteral("Nothing to change"), message,
                                 buildResultFields(out.kind, result.data), result.warnings, {}, logs);
            }
            return;
        }

        setLogs(logs, result.warnings, result.error.message);
        const QString title = actionFailureTitle(out.kind);
        m_statusText = QStringLiteral("%1: %2").arg(title, result.error.message);
        emit stateChanged();
        showErrorDialog(title, result.error.message, result.error.code, details, result.warnings, logs);
    });
    watcher->setFuture(QtConcurrent::run([config = m_config, kind, pluginId, archivePath, enableAfter,
                                          confirmed, plannedBackup, willExecute] {
        ActionOutcome out;
        out.kind = kind;
        out.pluginId = pluginId;
        out.archivePath = archivePath;
        out.enableAfter = enableAfter;
        out.confirmed = confirmed;
        out.executed = willExecute;
        opm::Engine engine(config);
        opm::ActionOptions options;
        options.dryRun = false;
        options.confirmed = confirmed;
        if (confirmed && kind == QLatin1String("delete"))
            options.plannedBackupPath = plannedBackup;
        if (kind == QLatin1String("enable"))
            out.result = engine.enable(pluginId, options);
        else if (kind == QLatin1String("disable"))
            out.result = engine.disable(pluginId, options);
        else if (kind == QLatin1String("delete"))
            out.result = engine.deletePlugin(pluginId, options);
        else if (kind == QLatin1String("backup_create"))
            out.result = engine.backupCreate(pluginId, options);
        else if (kind == QLatin1String("restore"))
            out.result = engine.backupRestore(archivePath, enableAfter, options);
        else
            out.result = opm::ActionResult::failure(QStringLiteral("invalid_argument"),
                                                    QStringLiteral("unknown action '%1'").arg(kind),
                                                    opm::ExitUsage);
        if (out.executed && !(out.result.error.code == QLatin1String("confirmation_required"))) {
            opm::LoadOptions loadOptions;
            loadOptions.forceRefresh = false;
            loadOptions.allowNetwork = true;
            loadOptions.writeCache = true;
            loadOptions.tolerateCatalogMissing = true;
            out.state = engine.loadState(loadOptions);
            const opm::ActionResult hist = engine.historyList(0);
            if (hist.ok)
                out.history = hist.data.value(QStringLiteral("events")).toList();
            out.haveState = true;
        }
        return out;
    }));
}

void Backend::requestEnable(const QString &pluginId)
{
    if (m_actionBusy || m_dialogOpen)
        return;
    startAction(QStringLiteral("enable"), pluginId, {}, false, false, Pending());
}

void Backend::requestDisable(const QString &pluginId)
{
    if (m_actionBusy || m_dialogOpen)
        return;
    startAction(QStringLiteral("disable"), pluginId, {}, false, false, Pending());
}

void Backend::requestDelete(const QString &pluginId)
{
    if (m_actionBusy || m_dialogOpen)
        return;
    startAction(QStringLiteral("delete"), pluginId, {}, false, false, Pending());
}

void Backend::requestBackup(const QString &pluginId)
{
    if (m_actionBusy || m_dialogOpen)
        return;
    startAction(QStringLiteral("backup_create"), pluginId, {}, false, false, Pending());
}

void Backend::requestReenable(const QString &pluginId)
{
    if (m_actionBusy || m_dialogOpen)
        return;
    m_actionBusy = true;
    m_statusText = QStringLiteral("Planning how to re-enable plugin '%1'…").arg(pluginId);
    emit busyChanged();
    emit stateChanged();

    auto *watcher = new QFutureWatcher<opm::ActionResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, pluginId] {
        const opm::ActionResult result = watcher->result();
        watcher->deleteLater();
        m_actionBusy = false;
        const QVariantList logs = logsFromResult(result);
        if (!result.ok) {
            const QVariantMap details = result.error.details.toVariantMap();
            setLogs(logs, result.warnings, result.error.message);
            m_statusText = QStringLiteral("Cannot re-enable plugin: %1").arg(result.error.message);
            emit busyChanged();
            emit stateChanged();
            showErrorDialog(QStringLiteral("Cannot re-enable plugin"), result.error.message,
                            result.error.code, details, result.warnings, logs);
            return;
        }
        const QVariantMap plan = result.data;
        const QString action = plan.value(QStringLiteral("action")).toString();
        if (plan.value(QStringLiteral("idempotent")).toBool() || plan.value(QStringLiteral("alreadyEnabled")).toBool()
            || !plan.contains(QStringLiteral("confirmationMessage"))) {
            QString name = plan.value(QStringLiteral("pluginName")).toString();
            if (name.isEmpty())
                name = pluginId;
            const QString message = QStringLiteral("Plugin '%1' is already enabled; nothing to do.").arg(name);
            setLogs(logs, result.warnings, {});
            m_statusText = message;
            emit busyChanged();
            emit stateChanged();
            showResultDialog(QStringLiteral("Nothing to change"), message,
                             buildResultFields(QStringLiteral("enable"), plan), result.warnings, {}, logs);
            return;
        }
        Pending pending;
        pending.pluginId = pluginId;
        pending.plan = plan;
        if (action == QLatin1String("enable")) {
            pending.kind = QStringLiteral("enable");
        } else if (action == QLatin1String("restore")) {
            pending.kind = QStringLiteral("restore");
            pending.archivePath = plan.value(QStringLiteral("archivePath")).toString();
            if (pending.archivePath.isEmpty())
                pending.archivePath = plan.value(QStringLiteral("backupArchive")).toString();
            pending.enableAfter = plan.value(QStringLiteral("enableAfter")).toBool();
        } else {
            const QString message = QStringLiteral("unsupported re-enable plan action '%1'").arg(action);
            setLogs(logs, result.warnings, message);
            m_statusText = message;
            emit busyChanged();
            emit stateChanged();
            showErrorDialog(QStringLiteral("Cannot re-enable plugin"), message,
                            QStringLiteral("invalid_argument"), {}, result.warnings, logs);
            return;
        }
        setLogs(logs, result.warnings, {});
        m_statusText = QStringLiteral("Waiting for confirmation: re-enable '%1'").arg(pluginId);
        emit busyChanged();
        emit stateChanged();
        showConfirmDialog(plan, result.warnings, pending, logs);
    });
    watcher->setFuture(QtConcurrent::run([config = m_config, pluginId] {
        opm::Engine engine(config);
        return engine.planReenable(pluginId);
    }));
}

void Backend::confirmPending()
{
    if (!m_dialogOpen || !m_dialogHasConfirm || m_actionBusy)
        return;
    const Pending pending = m_pending;
    if (pending.kind.isEmpty() || pending.pluginId.isEmpty())
        return;
    resetDialog();
    startAction(pending.kind, pending.pluginId, pending.archivePath, pending.enableAfter, true, pending);
}

void Backend::showOpenError(const QString &message, const QString &path)
{
    m_statusText = message;
    showErrorDialog(QStringLiteral("Cannot open path"), message, QStringLiteral("open_failed"),
                    {{QStringLiteral("path"), path}}, {}, {});
    emit stateChanged();
}

void Backend::openArchive(const QString &archivePath)
{
    const QString expanded = opm::expandHome(archivePath.trimmed());
    if (expanded.isEmpty()) {
        showOpenError(QStringLiteral("No backup archive path was given."), archivePath);
        return;
    }
    QFileInfo info(expanded);
    if (!info.exists()) {
        showOpenError(QStringLiteral("Backup archive does not exist: %1").arg(expanded), expanded);
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(info.absoluteFilePath())))
        showOpenError(QStringLiteral("Could not open backup archive: %1").arg(info.absoluteFilePath()),
                      info.absoluteFilePath());
}

void Backend::openArchiveFolder(const QString &archivePath)
{
    const QString expanded = opm::expandHome(archivePath.trimmed());
    if (expanded.isEmpty()) {
        openBackupsFolder();
        return;
    }
    QFileInfo info(expanded);
    const QString folder = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
    if (!QFileInfo::exists(folder)) {
        showOpenError(QStringLiteral("Backup folder does not exist: %1").arg(folder), folder);
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
        showOpenError(QStringLiteral("Could not open backup folder: %1").arg(folder), folder);
}

void Backend::openBackupsFolder()
{
    const QString folder = m_config.backupDir;
    if (!QFileInfo::exists(folder)) {
        showOpenError(QStringLiteral("Backup folder does not exist yet: %1").arg(folder), folder);
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
        showOpenError(QStringLiteral("Could not open backup folder: %1").arg(folder), folder);
}
