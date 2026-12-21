#pragma once

#include "backup.h"
#include "catalog.h"
#include "commandrunner.h"
#include "history.h"
#include "localplugins.h"
#include "lockguard.h"
#include "origins.h"
#include "paths.h"
#include "types.h"

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace opm {

struct LoadOptions {
    bool forceRefresh = false;
    // If false, only the on-disk cache is read (stale cache accepted, no network).
    bool allowNetwork = true;
    // False forbids writing the catalog cache (used by --dry-run).
    bool writeCache = true;
    // True keeps going with local plugins when the catalog is unavailable
    // (GUI); false turns catalog failure into an error (CLI list/status/actions).
    bool tolerateCatalogMissing = true;
    // Internal: ignore these explicit origin overrides while merging (used by
    // `origin clear --dry-run` to preview the detected origin).
    QStringList ignoreOverrideIds;
};

struct MergedState {
    bool ok = true;
    int exitCode = ExitOk;
    ActionError error;
    QVector<PluginRecord> records;
    CommandLogs logs;
    QStringList warnings;
    QJsonObject catalogMeta;
};

struct Counts {
    int total = 0;
    int official = 0;
    int custom = 0;
    int installed = 0;
    int enabled = 0;
    int disabled = 0;
    int notInstalled = 0;
    int builtin = 0;
    int customLocal = 0;
    QVariantMap toVariantMap() const;
};

struct ActionOptions {
    bool dryRun = false;
    // True means the user already confirmed (CLI --yes, or the GUI dialog).
    // Without it a non-dry-run mutating action returns confirmation_required.
    bool confirmed = false;
    // Reuse the archive path shown in a confirmation plan; if that name is
    // taken a collision suffix is added instead.
    QString plannedBackupPath;
};

// Public core API shared with the CLI and GUI. All methods are synchronous and
// safe to call from a worker thread; the GUI runs them via QtConcurrent.
class Engine {
public:
    explicit Engine(const Config &config = Config::fromEnvironment()) : m_config(config) {}

    const Config &config() const { return m_config; }

    static QString securityWarning();

    // Merge official catalog entries (installed or not) with local plugins from
    // the plugins dir and omarchy discovery. See COLLAB_API.md for origin rules.
    MergedState loadState(const LoadOptions &options = LoadOptions()) const;

    ActionResult catalogList(bool forceRefresh, const QString &search, const QString &originFilter,
                             const QString &stateFilter, int limit, int offset, bool writeCache) const;
    ActionResult status(const QString &pluginId) const;
    ActionResult historyList(int limit) const;

    ActionResult enable(const QString &pluginId, const ActionOptions &options) const;
    ActionResult disable(const QString &pluginId, const ActionOptions &options) const;
    ActionResult deletePlugin(const QString &pluginId, const ActionOptions &options) const;
    ActionResult backupCreate(const QString &pluginId, const ActionOptions &options) const;
    ActionResult backupRestore(const QString &archivePath, bool enableAfter, const ActionOptions &options) const;
    ActionResult setOrigin(const QString &pluginId, const QString &origin, bool dryRun) const;
    ActionResult clearOrigin(const QString &pluginId, bool dryRun) const;
    // Dry-run only: plan re-enabling a previously used/removed plugin. Installed
    // or installable official plugins use enable; custom plugins with a backup
    // archive use backup restore + enable.
    ActionResult planReenable(const QString &pluginId) const;

    static Counts computeCounts(const QVector<PluginRecord> &records);
    static bool recordMatchesSearch(const PluginRecord &record, const QString &searchLower);
    static bool recordMatchesOrigin(const PluginRecord &record, const QString &originFilter);
    static bool recordMatchesState(const PluginRecord &record, const QString &stateFilter);

    struct OriginDecision {
        QString origin;
        QString reason;
        bool builtin = false;
    };
    static OriginDecision detectOrigin(const PluginRecord &record, const CatalogEntry *catalogEntry,
                                       const LocalPlugin *localPlugin,
                                       const QMap<QString, OriginOverride> &overrides);
    // Validates the catalog's repo/installCommand pair and returns the URL that
    // may be passed to `omarchy plugin add <url> --yes`.
    static QString validatedInstallUrl(const CatalogEntry &entry, QString *error = nullptr);

private:
    ActionResult enableInternal(const QString &pluginId, const ActionOptions &options,
                                CommandLogs *logs, QStringList *warnings) const;
    ActionResult disableInternal(const QString &pluginId, const ActionOptions &options,
                                 CommandLogs *logs, QStringList *warnings) const;
    ActionResult deleteInternal(const QString &pluginId, const ActionOptions &options,
                                CommandLogs *logs, QStringList *warnings) const;
    ActionResult backupCreateInternal(const QString &pluginId, const ActionOptions &options,
                                      CommandLogs *logs, QStringList *warnings) const;
    ActionResult backupRestoreInternal(const QString &archivePath, bool enableAfter,
                                       const ActionOptions &options, CommandLogs *logs,
                                       QStringList *warnings) const;

    void appendHistory(const HistoryEvent &event, QStringList *warnings) const;
    HistoryEvent makeEvent(const QString &pluginId, const QString &pluginName, const QString &origin,
                           const QString &action, const QString &backupArchive, const QString &version,
                           const QString &status, const QString &error, const QString &detail,
                           const CommandLogs &logs) const;
    static QString failureDetail(const CommandResult &result);

    Config m_config;
};

} // namespace opm
