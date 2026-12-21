#include "engine.h"

#include "commandrunner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QUuid>

namespace opm {

namespace {

QVariantList logsVariant(const CommandLogs &logs)
{
    return logsToJson(logs).toVariantList();
}

QVariantMap stepMap(const QString &step, const QString &program, const QStringList &args)
{
    QVariantMap m;
    m.insert("step", step);
    m.insert("command", displayCommand(program, args));
    m.insert("argv", QStringList{program} + args);
    return m;
}

QString stderrDetail(const CommandResult &r)
{
    const QString err = r.stderrText.trimmed();
    if (!err.isEmpty())
        return err;
    if (!r.error.isEmpty())
        return r.error;
    return QStringLiteral("exit %1").arg(r.exitCode);
}

QVariantMap withLogs(QVariantMap details, const CommandLogs &logs)
{
    details.insert("logs", logsVariant(logs));
    return details;
}

bool pathPresent(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

QString resolveArchivePath(const Config &config, const QString &raw)
{
    const QString expanded = expandHome(raw.trimmed());
    if (expanded.isEmpty())
        return {};
    QFileInfo info(expanded);
    if (!info.isAbsolute()) {
        if (info.exists() || info.isSymLink()) {
            return QDir::cleanPath(QDir::current().absoluteFilePath(expanded));
        }
        // Convenience: a bare archive file name is also looked up in the backup directory.
        const QString inBackup = childPath(config.backupDir, info.fileName());
        if (QFileInfo::exists(inBackup) || QFileInfo(inBackup).isSymLink())
            return inBackup;
        return QDir::cleanPath(QDir::current().absoluteFilePath(expanded));
    }
    return QDir::cleanPath(info.absoluteFilePath());
}

void runRescan(const Config &config, CommandLogs *logs, QStringList *warnings)
{
    const CommandResult r = CommandRunner::run("rescan", config.shellBin,
                                               {"shell", "rescanPlugins"}, logs, 15000);
    if (!r.ok()) {
        warnings->append(QStringLiteral("rescan_failed: %1 shell rescanPlugins failed: %2")
                             .arg(config.shellBin, stderrDetail(r)));
    }
}

bool acquireOrFail(const Config &config, LockGuard &lock, bool dryRun, ActionResult *failure)
{
    if (dryRun)
        return true;
    QString error;
    QString code;
    if (!lock.acquire(&error, &code)) {
        *failure = ActionResult::failure(code.isEmpty() ? QStringLiteral("lock_busy") : code, error,
                                         ExitExternal, {{"lockPath", config.lockPath()}});
        return false;
    }
    return true;
}

} // namespace

QString Engine::failureDetail(const CommandResult &result)
{
    return stderrDetail(result);
}

HistoryEvent Engine::makeEvent(const QString &pluginId, const QString &pluginName, const QString &origin,
                               const QString &action, const QString &backupArchive, const QString &version,
                               const QString &status, const QString &error, const QString &detail,
                               const CommandLogs &logs) const
{
    HistoryEvent e;
    e.id = HistoryStore::makeId();
    e.pluginId = pluginId;
    e.pluginName = pluginName;
    e.origin = (origin == QLatin1String("official")) ? QStringLiteral("official") : QStringLiteral("custom");
    e.action = action;
    e.backupArchive = backupArchive;
    e.timestamp = isoNowUtc();
    e.version = version;
    e.status = (status == QLatin1String("failed")) ? QStringLiteral("failed") : QStringLiteral("success");
    e.error = error;
    e.detail = detail;
    e.logs = logs;
    return e;
}

void Engine::appendHistory(const HistoryEvent &event, QStringList *warnings) const
{
    HistoryStore store(m_config);
    QString error;
    if (!store.appendLocked(event, &error)) {
        if (warnings) {
            warnings->append(QStringLiteral("history_write_failed: could not persist history event at %1: %2")
                                 .arg(m_config.historyPath(), error));
        }
    }
}

ActionResult Engine::backupRestore(const QString &archivePath, bool enableAfter, const ActionOptions &options) const
{
    CommandLogs logs;
    QStringList warnings;
    LockGuard lock(m_config, !options.dryRun);
    ActionResult lockFailure;
    if (!acquireOrFail(m_config, lock, options.dryRun, &lockFailure))
        return lockFailure;
    return backupRestoreInternal(archivePath, enableAfter, options, &logs, &warnings);
}

ActionResult Engine::backupRestoreInternal(const QString &archivePathIn, bool enableAfter,
                                           const ActionOptions &options, CommandLogs *logs,
                                           QStringList *warnings) const
{
    const bool dry = options.dryRun;
    const QString resolved = resolveArchivePath(m_config, archivePathIn);
    if (resolved.isEmpty()) {
        return ActionResult::failure(QStringLiteral("archive_not_found"),
                                     QStringLiteral("archive path is empty"), ExitUsage);
    }
    const QFileInfo archiveInfo(resolved);
    if (!archiveInfo.exists() || !archiveInfo.isFile()) {
        return ActionResult::failure(QStringLiteral("archive_not_found"),
                                     QStringLiteral("backup archive does not exist or is not a file: %1").arg(resolved),
                                     ExitUsage, withLogs({{"archive", archivePathIn}, {"resolved", resolved}}, *logs),
                                     *warnings);
    }
    const QString format = BackupManager::formatForArchive(resolved);
    if (format.isEmpty()) {
        return ActionResult::failure(QStringLiteral("unsupported_archive"),
                                     QStringLiteral("unsupported archive extension for %1 (expected .tar.xz or .7z)")
                                         .arg(resolved),
                                     ExitUsage,
                                     withLogs({{"archive", resolved}, {"supported", QStringList{".tar.xz", ".7z"}}},
                                              *logs),
                                     *warnings);
    }
    if (archiveInfo.size() <= 0) {
        return ActionResult::failure(QStringLiteral("corrupt_archive"),
                                     QStringLiteral("backup archive is empty: %1").arg(resolved), ExitBackup,
                                     withLogs({{"archive", resolved}}, *logs), *warnings);
    }

    BackupManager backups(m_config);
    BackupMetadata meta;
    bool sidecarExists = false;
    QString sidecarError;
    if (!BackupManager::readSidecar(resolved, &meta, &sidecarExists, &sidecarError)) {
        return ActionResult::failure(QStringLiteral("corrupt_archive"),
                                     QStringLiteral("backup metadata sidecar is invalid: %1").arg(sidecarError),
                                     ExitBackup, withLogs({{"archive", resolved}}, *logs), *warnings);
    }
    const QString derivedId = BackupManager::derivePluginId(resolved);
    const QString sidecarId = sidecarExists ? meta.pluginId : QString();
    if (!sidecarId.isEmpty() && !derivedId.isEmpty() && sidecarId != derivedId) {
        return ActionResult::failure(
            QStringLiteral("archive_metadata_mismatch"),
            QStringLiteral("backup sidecar names plugin '%1' but archive file name names '%2'; refusing restore")
                .arg(sidecarId, derivedId),
            ExitUsage, withLogs({{"archive", resolved}, {"sidecarPluginId", sidecarId}, {"fileNamePluginId", derivedId}},
                                *logs),
            *warnings);
    }
    const QString pluginId = !sidecarId.isEmpty() ? sidecarId : derivedId;
    if (pluginId.isEmpty() || !isValidPluginId(pluginId)) {
        return ActionResult::failure(
            QStringLiteral("invalid_archive_name"),
            QStringLiteral("cannot determine a valid plugin id from archive '%1' or its sidecar; expected a file name "
                           "like '<plugin-id>-YYYYMMDDTHHMMSSZ.tar.xz' or a valid '.meta.json' sidecar")
                .arg(resolved),
            ExitUsage, withLogs({{"archive", resolved}}, *logs), *warnings);
    }
    const QString pluginName = !meta.pluginName.isEmpty() ? meta.pluginName : pluginId;
    QString origin = (meta.origin == QLatin1String("official")) ? QStringLiteral("official")
                                                                : QStringLiteral("custom");
    const QString metaVersion = meta.version;
    const QString target = childPath(m_config.pluginsDir, pluginId);

    // Validate entries before touching the plugins directory.
    const ArchiveListResult listed = backups.listEntries(resolved, format, logs, "inspect_archive");
    if (!listed.ok) {
        const int exit = listed.toolMissing ? ExitExternal : ExitBackup;
        const QString code = listed.toolMissing ? QStringLiteral("external_tool_unavailable")
                                                : QStringLiteral("corrupt_archive");
        return ActionResult::failure(code,
                                     listed.toolMissing
                                         ? QStringLiteral("cannot inspect archive %1: %2").arg(resolved, listed.error)
                                         : QStringLiteral("backup archive is corrupt or unreadable: %1").arg(listed.error),
                                     exit, withLogs({{"archive", resolved}, {"format", format}}, *logs), *warnings);
    }
    QString entriesError;
    if (!BackupManager::validateEntries(listed.entries, pluginId, &entriesError)) {
        return ActionResult::failure(QStringLiteral("unsafe_archive"),
                                     QStringLiteral("refusing to restore archive %1: %2").arg(resolved, entriesError),
                                     ExitUsage,
                                     withLogs({{"archive", resolved}, {"pluginId", pluginId}, {"reason", entriesError}},
                                              *logs),
                                     *warnings);
    }
    const ArchiveSafetyResult safety = backups.checkArchiveSafety(resolved, format, pluginId, logs);
    if (!safety.ok) {
        const int exit = safety.toolMissing ? ExitExternal : (safety.corrupt ? ExitBackup : ExitUsage);
        const QString code = safety.toolMissing ? QStringLiteral("external_tool_unavailable")
                                                : (safety.corrupt ? QStringLiteral("corrupt_archive")
                                                                  : QStringLiteral("unsafe_archive"));
        return ActionResult::failure(code, QStringLiteral("refusing to restore archive %1: %2").arg(resolved, safety.error),
                                     exit, withLogs({{"archive", resolved}, {"pluginId", pluginId}}, *logs), *warnings);
    }
    if (pathPresent(target)) {
        return ActionResult::failure(QStringLiteral("target_exists"),
                                     QStringLiteral("plugin '%1' already exists at %2; restore refuses to overwrite it")
                                         .arg(pluginId, target),
                                     ExitUsage,
                                     withLogs({{"pluginId", pluginId}, {"targetPath", target}, {"archive", resolved}},
                                              *logs),
                                     *warnings);
    }

    if (enableAfter)
        *warnings << securityWarning();

    const QString extractTool = format == "tar.xz" ? BackupManager::findTool("tar") : BackupManager::findTool("7z");
    QVariantList steps;
    if (format == "tar.xz")
        steps << stepMap("restore_extract", extractTool.isEmpty() ? QStringLiteral("tar") : extractTool,
                         {"-xJf", resolved, "-C", QStringLiteral("<staging>"), "--no-same-owner"});
    else
        steps << stepMap("restore_extract", extractTool.isEmpty() ? QStringLiteral("7z") : extractTool,
                         {"x", "-y", "-bd", "-o<staging>", resolved});
    steps << stepMap("rescan", m_config.shellBin, {"shell", "rescanPlugins"});
    if (enableAfter)
        steps << stepMap("enable", m_config.omarchyBin, {"plugin", "enable", pluginId});

    QString confirmMessage = QStringLiteral("Restore plugin '%1' (origin: %2, version: %3) from %4 (format %5) to %6?\n\n"
                                            "The archive is extracted to a staging directory inside the plugins "
                                            "directory and moved into place. Restore refuses to overwrite an existing "
                                            "plugin. Symlinks are preserved without touching their targets.")
                                 .arg(pluginName, origin, metaVersion.isEmpty() ? QStringLiteral("unknown") : metaVersion,
                                      resolved, format, target);
    if (enableAfter)
        confirmMessage += QStringLiteral("\n\nAfter restoring, the plugin will be enabled.\n\n") + securityWarning();

    QVariantMap plan;
    plan.insert("action", "restore");
    plan.insert("mode", enableAfter ? QStringLiteral("restore_and_enable") : QStringLiteral("restore"));
    plan.insert("pluginId", pluginId);
    plan.insert("pluginName", pluginName);
    plan.insert("origin", origin);
    plan.insert("version", metaVersion);
    plan.insert("archivePath", resolved);
    plan.insert("backupArchive", resolved);
    plan.insert("format", format);
    plan.insert("sidecarPath", sidecarExists ? QVariant(resolved + ".meta.json") : QVariant());
    plan.insert("metadata", sidecarExists ? QVariant(meta.toJson().toVariantMap()) : QVariant());
    plan.insert("targetPath", target);
    plan.insert("enableAfter", enableAfter);
    plan.insert("steps", steps);
    if (enableAfter)
        plan.insert("securityWarning", securityWarning());
    plan.insert("confirmationMessage", confirmMessage);

    if (dry) {
        QVariantMap data = plan;
        data.insert("dryRun", true);
        data.insert("changed", false);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }
    if (!options.confirmed) {
        return ActionResult::failure(QStringLiteral("confirmation_required"), confirmMessage, ExitUsage,
                                     withLogs(plan, *logs), *warnings);
    }

    auto failRestored = [&](const QString &code, const QString &message, int exit, const QString &detail,
                            QVariantMap details) {
        appendHistory(makeEvent(pluginId, pluginName, origin, "restored", resolved, metaVersion, "failed",
                                message, detail, *logs),
                      warnings);
        return ActionResult::failure(code, message, exit, withLogs(details, *logs), *warnings);
    };

    if (!QDir().mkpath(m_config.pluginsDir)) {
        return failRestored(QStringLiteral("restore_failed"),
                            QStringLiteral("cannot create plugins directory %1").arg(m_config.pluginsDir), ExitExternal,
                            QStringLiteral("plugins directory creation failed"),
                            {{"pluginId", pluginId}, {"archive", resolved}, {"targetPath", target}});
    }
    const QString staging = childPath(m_config.pluginsDir,
                                      QStringLiteral(".omarchy-pm-restore-")
                                          + QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QDir().mkpath(staging)) {
        return failRestored(QStringLiteral("restore_failed"),
                            QStringLiteral("cannot create staging directory %1").arg(staging), ExitExternal,
                            QStringLiteral("staging directory creation failed"),
                            {{"pluginId", pluginId}, {"archive", resolved}, {"targetPath", target}});
    }
    auto cleanupStaging = [&] { QDir(staging).removeRecursively(); };

    // Re-check after taking the lock and creating staging (another process may
    // have installed the plugin in the meantime).
    if (pathPresent(target)) {
        cleanupStaging();
        return ActionResult::failure(QStringLiteral("target_exists"),
                                     QStringLiteral("plugin '%1' already exists at %2; restore refuses to overwrite it")
                                         .arg(pluginId, target),
                                     ExitUsage,
                                     withLogs({{"pluginId", pluginId}, {"targetPath", target}, {"archive", resolved}},
                                              *logs),
                                     *warnings);
    }
    QString extractError;
    bool toolMissing = false;
    if (!backups.extract(resolved, format, staging, logs, &extractError, &toolMissing)) {
        cleanupStaging();
        return failRestored(toolMissing ? QStringLiteral("external_tool_unavailable")
                                        : QStringLiteral("corrupt_archive"),
                            toolMissing
                                ? QStringLiteral("cannot extract archive %1: %2").arg(resolved, extractError)
                                : QStringLiteral("failed to extract backup archive %1: %2").arg(resolved, extractError),
                            toolMissing ? ExitExternal : ExitBackup,
                            QStringLiteral("archive extraction failed"),
                            {{"pluginId", pluginId}, {"archive", resolved}, {"format", format}});
    }

    const QString stagingEntry = childPath(staging, pluginId);
    QFileInfo entryInfo(stagingEntry);
    if (!entryInfo.exists() && !entryInfo.isSymLink()) {
        cleanupStaging();
        return failRestored(QStringLiteral("corrupt_archive"),
                            QStringLiteral("archive did not contain the expected top-level plugin entry '%1'")
                                .arg(pluginId),
                            ExitBackup, QStringLiteral("top-level plugin entry missing after extraction"),
                            {{"pluginId", pluginId}, {"archive", resolved}});
    }
    if (!entryInfo.isDir() && !entryInfo.isSymLink()) {
        cleanupStaging();
        return failRestored(QStringLiteral("corrupt_archive"),
                            QStringLiteral("archive top-level entry '%1' is not a directory or symlink").arg(pluginId),
                            ExitBackup, QStringLiteral("top-level plugin entry has unexpected type"),
                            {{"pluginId", pluginId}, {"archive", resolved}});
    }

    // 7z (unlike tar) does not preserve the text of an absolute symlink target
    // when extracting; rebuild the top-level symlink from the trusted sidecar
    // so the restored plugin points where it originally pointed.
    if (entryInfo.isSymLink() && format == QLatin1String("7z") && sidecarExists && meta.isSymlink
        && !meta.symlinkTarget.isEmpty() && entryInfo.symLinkTarget() != meta.symlinkTarget) {
        QFile::remove(stagingEntry);
        const bool linked = QFile::link(meta.symlinkTarget, stagingEntry);
        entryInfo.refresh();
        if (!linked || !entryInfo.isSymLink()) {
            cleanupStaging();
            return failRestored(QStringLiteral("restore_failed"),
                                QStringLiteral("could not recreate symlink '%1' -> '%2' after 7z extraction")
                                    .arg(stagingEntry, meta.symlinkTarget),
                                ExitExternal, QStringLiteral("symlink restoration failed"),
                                {{"pluginId", pluginId}, {"archive", resolved}});
        }
    }

    if (!QFile::rename(stagingEntry, target)) {
        const bool conflict = pathPresent(target);
        cleanupStaging();
        return failRestored(conflict ? QStringLiteral("target_exists") : QStringLiteral("restore_failed"),
                            conflict ? QStringLiteral("plugin '%1' already exists at %2; restore refuses to overwrite it")
                                           .arg(pluginId, target)
                                     : QStringLiteral("could not move restored plugin '%1' into place at %2")
                                           .arg(pluginId, target),
                            conflict ? ExitUsage : ExitExternal,
                            QStringLiteral("final rename failed"),
                            {{"pluginId", pluginId}, {"archive", resolved}, {"targetPath", target}});
    }
    cleanupStaging();

    runRescan(m_config, logs, warnings);

    // Determine the restored plugin's actual manifest version/name where available.
    LocalPlugin restored;
    QString manifestError;
    const bool manifestOk = LocalScanner::readManifest(target, &restored, &manifestError);
    const QString restoredVersion = (manifestOk && !restored.version.isEmpty()) ? restored.version : metaVersion;
    QString restoredName = pluginName;
    if (restoredName == pluginId && manifestOk && !restored.name.isEmpty())
        restoredName = restored.name;

    appendHistory(makeEvent(pluginId, restoredName, origin, "restored", resolved, restoredVersion, "success", {},
                            QStringLiteral("Restored %1 to %2").arg(resolved, target), *logs),
                  warnings);

    if (enableAfter) {
        const CommandResult en = CommandRunner::run("enable", m_config.omarchyBin,
                                                    {"plugin", "enable", pluginId}, logs, 120000);
        if (!en.ok()) {
            const QString err = stderrDetail(en);
            const QString msg = QStringLiteral("plugin '%1' was restored to %2, but enabling it failed: %3")
                                    .arg(pluginId, target, err);
            appendHistory(makeEvent(pluginId, restoredName, origin, "enabled", {}, restoredVersion, "failed",
                                    msg, QStringLiteral("restored; omarchy plugin enable failed"), *logs),
                          warnings);
            QVariantMap details = plan;
            details.insert("pluginName", restoredName);
            details.insert("version", restoredVersion);
            details.insert("archiveRestored", true);
            details.insert("restored", true);
            details.insert("installed", true);
            details.insert("enabled", false);
            details.insert("state", "disabled");
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("enable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
        appendHistory(makeEvent(pluginId, restoredName, origin, "enabled", {}, restoredVersion, "success", {},
                                QStringLiteral("Enabled plugin after restore"), *logs),
                      warnings);
    }

    QVariantMap data = plan;
    data.insert("pluginName", restoredName);
    data.insert("version", restoredVersion);
    data.insert("dryRun", false);
    data.insert("changed", true);
    data.insert("idempotent", false);
    data.insert("restored", true);
    data.insert("archiveRestored", true);
    data.insert("installed", true);
    data.insert("enabled", enableAfter);
    data.insert("state", enableAfter ? QStringLiteral("enabled") : QStringLiteral("disabled"));
    data.insert("logs", logsVariant(*logs));
    return ActionResult::success(data, *warnings);
}

} // namespace opm
