#include "engine.h"

#include "commandrunner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

namespace opm {

namespace {

QString deleteWarning()
{
    return QStringLiteral(
        "Deleting a plugin is irreversible except for the backup archive created immediately before "
        "deletion. If creating or verifying that backup fails, the plugin is not deleted. The archive "
        "contains the plugin's files, not data stored elsewhere.");
}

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

void runRescan(const Config &config, CommandLogs *logs, QStringList *warnings)
{
    const CommandResult r = CommandRunner::run("rescan", config.shellBin,
                                               {"shell", "rescanPlugins"}, logs, 15000);
    if (!r.ok()) {
        warnings->append(QStringLiteral("rescan_failed: %1 shell rescanPlugins failed: %2")
                             .arg(config.shellBin, stderrDetail(r)));
    }
}

const PluginRecord *findRecord(const MergedState &state, const QString &id)
{
    for (const PluginRecord &r : state.records)
        if (r.id == id)
            return &r;
    return nullptr;
}

bool pathPresent(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

bool pathIsSymlink(const QString &path)
{
    return QFileInfo(path).isSymLink();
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

// --- enable -----------------------------------------------------------------

ActionResult Engine::enable(const QString &pluginId, const ActionOptions &options) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    CommandLogs logs;
    QStringList warnings;
    LockGuard lock(m_config, !options.dryRun);
    ActionResult lockFailure;
    if (!acquireOrFail(m_config, lock, options.dryRun, &lockFailure))
        return lockFailure;
    return enableInternal(pluginId, options, &logs, &warnings);
}

ActionResult Engine::enableInternal(const QString &pluginId, const ActionOptions &options,
                                    CommandLogs *logs, QStringList *warnings) const
{
    const bool dry = options.dryRun;
    LoadOptions loadOpts;
    loadOpts.allowNetwork = true;
    loadOpts.writeCache = !dry;
    loadOpts.tolerateCatalogMissing = true;
    const MergedState state = loadState(loadOpts);
    *warnings << state.warnings;
    *logs << state.logs;
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     withLogs(state.error.details.toVariantMap(), *logs), *warnings);

    const PluginRecord *rec = findRecord(state, pluginId);
    if (!rec) {
        return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                     QStringLiteral("plugin '%1' was not found in the catalog or locally")
                                         .arg(pluginId),
                                     ExitUsage, withLogs({{"pluginId", pluginId}}, *logs), *warnings);
    }
    const QString id = rec->id;
    const QString origin = rec->origin;
    *warnings << securityWarning();

    // Idempotent no-op: already enabled, no confirmation and no new history.
    if (rec->enabled) {
        *warnings << QStringLiteral("already_enabled: plugin '%1' is already enabled").arg(id);
        QVariantMap data;
        data.insert("action", "enable");
        data.insert("changed", false);
        data.insert("idempotent", true);
        data.insert("alreadyEnabled", true);
        data.insert("pluginId", id);
        data.insert("pluginName", rec->name);
        data.insert("origin", origin);
        data.insert("installed", rec->installed);
        data.insert("enabled", true);
        data.insert("state", "enabled");
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }

    const bool builtin = rec->builtin;
    if (!builtin && origin == QLatin1String("custom") && !rec->installed) {
        return ActionResult::failure(
            QStringLiteral("custom_not_installed"),
            QStringLiteral("plugin '%1' is a custom plugin and is not installed; custom plugins are never "
                           "installed from the web. Restore its backup first or install it manually.")
                .arg(id),
            ExitUsage,
            withLogs({{"pluginId", id}, {"pluginName", rec->name}, {"origin", origin}}, *logs), *warnings);
    }

    QString mode;
    QVariantList steps;
    QString confirmMessage;
    if (builtin) {
        mode = QStringLiteral("enable_builtin");
        steps << stepMap("enable", m_config.omarchyBin, {"plugin", "enable", id});
        confirmMessage = QStringLiteral("Enable built-in plugin '%1'? It stays protected and installed; this only "
                                        "turns it on.")
                             .arg(rec->name);
    } else if (origin == QLatin1String("custom")) {
        mode = QStringLiteral("enable_custom_local");
        steps << stepMap("enable", m_config.omarchyBin, {"plugin", "enable", id});
        confirmMessage = QStringLiteral("Enable custom plugin '%1'?\n\n%2").arg(rec->name, securityWarning());
    } else if (rec->installed) {
        mode = QStringLiteral("enable_official_installed");
        steps << stepMap("enable", m_config.omarchyBin, {"plugin", "enable", id});
        confirmMessage = QStringLiteral("Enable official plugin '%1'?\n\n%2").arg(rec->name, securityWarning());
    } else {
        mode = QStringLiteral("install_and_enable_official");
        if (rec->installUrl.isEmpty()) {
            QVariantMap details;
            details.insert("pluginId", id);
            details.insert("pluginName", rec->name);
            details.insert("origin", origin);
            details.insert("installAvailable", rec->installAvailable);
            details.insert("catalogListed", rec->catalogListed);
            details.insert("reason", rec->installUrlError.isEmpty()
                                         ? QStringLiteral("plugin has no web-installable catalog repository")
                                         : rec->installUrlError);
            return ActionResult::failure(QStringLiteral("install_unavailable"),
                                         QStringLiteral("plugin '%1' cannot be installed from the web: %2")
                                             .arg(id, details.value("reason").toString()),
                                         ExitUsage, withLogs(details, *logs), *warnings);
        }
        steps << stepMap("install", m_config.omarchyBin,
                         {"plugin", "add", rec->installUrl, "--yes"});
        steps << stepMap("enable", m_config.omarchyBin, {"plugin", "enable", id});
        confirmMessage = QStringLiteral("Install and enable official plugin '%1' from %2?\n\n"
                                        "This downloads and runs third-party code from the catalog repository. "
                                        "Only continue if you trust the author and repository.\n\n%3")
                             .arg(rec->name, rec->repo, securityWarning());
    }

    QVariantMap plan;
    plan.insert("action", "enable");
    plan.insert("mode", mode);
    plan.insert("pluginId", id);
    plan.insert("pluginName", rec->name);
    plan.insert("origin", origin);
    plan.insert("originReason", rec->originReason);
    plan.insert("installed", rec->installed);
    plan.insert("enabled", rec->enabled);
    plan.insert("builtin", builtin);
    plan.insert("repo", rec->repo);
    plan.insert("version", rec->version);
    plan.insert("steps", steps);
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

    auto addDataFields = [&](QVariantMap &data, bool installedNow) {
        data.insert("action", "enable");
        data.insert("mode", mode);
        data.insert("pluginId", id);
        data.insert("pluginName", rec->name);
        data.insert("origin", origin);
        data.insert("changed", true);
        data.insert("idempotent", false);
        data.insert("installedNow", installedNow);
        data.insert("installed", true);
        data.insert("enabled", true);
        data.insert("state", "enabled");
        data.insert("logs", logsVariant(*logs));
    };

    if (builtin || origin == QLatin1String("custom") || rec->installed) {
        const CommandResult r = CommandRunner::run("enable", m_config.omarchyBin,
                                                   {"plugin", "enable", id}, logs, 120000);
        if (!r.ok()) {
            const QString err = stderrDetail(r);
            const QString msg = QStringLiteral("failed to enable plugin '%1': %2").arg(id, err);
            appendHistory(makeEvent(id, rec->name, origin, "enabled", {}, rec->version, "failed",
                                    msg, QStringLiteral("omarchy plugin enable failed"), *logs),
                          warnings);
            QVariantMap details;
            details.insert("pluginId", id);
            details.insert("pluginName", rec->name);
            details.insert("origin", origin);
            details.insert("installed", rec->installed);
            details.insert("enabled", false);
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("enable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
        appendHistory(makeEvent(id, rec->name, origin, "enabled", {}, rec->version, "success", {},
                                QStringLiteral("Enabled plugin"), *logs),
                      warnings);
        QVariantMap data;
        addDataFields(data, false);
        return ActionResult::success(data, *warnings);
    }

    // Official, catalog-listed and not installed: validated web install, then enable.
    const CommandResult add = CommandRunner::run("install", m_config.omarchyBin,
                                                 {"plugin", "add", rec->installUrl, "--yes"},
                                                 logs, 600000);
    if (!add.ok()) {
        const QString err = stderrDetail(add);
        const QString msg = QStringLiteral("failed to install plugin '%1' from %2: %3")
                                .arg(id, rec->repo, err);
        appendHistory(makeEvent(id, rec->name, origin, "installed", {}, rec->version, "failed",
                                msg, QStringLiteral("omarchy plugin add failed"), *logs),
                      warnings);
        QVariantMap details;
        details.insert("pluginId", id);
        details.insert("pluginName", rec->name);
        details.insert("origin", origin);
        details.insert("repo", rec->repo);
        details.insert("installUrl", rec->installUrl);
        details.insert("installed", false);
        details.insert("enabled", false);
        details.insert("failureOutput", err);
        return ActionResult::failure(QStringLiteral("install_failed"), msg, ExitExternal,
                                     withLogs(details, *logs), *warnings);
    }
    appendHistory(makeEvent(id, rec->name, origin, "installed", {}, rec->version, "success", {},
                            QStringLiteral("Installed from %1").arg(rec->repo), *logs),
                  warnings);

    const CommandResult en = CommandRunner::run("enable", m_config.omarchyBin,
                                                {"plugin", "enable", id}, logs, 120000);
    if (!en.ok()) {
        const QString err = stderrDetail(en);
        const QString msg = QStringLiteral("plugin '%1' was installed, but enabling it failed: %2")
                                .arg(id, err);
        appendHistory(makeEvent(id, rec->name, origin, "enabled", {}, rec->version, "failed",
                                msg, QStringLiteral("installed; omarchy plugin enable failed"), *logs),
                      warnings);
        QVariantMap details;
        details.insert("pluginId", id);
        details.insert("pluginName", rec->name);
        details.insert("origin", origin);
        details.insert("repo", rec->repo);
        details.insert("installed", true);
        details.insert("enabled", false);
        details.insert("failureOutput", err);
        return ActionResult::failure(QStringLiteral("enable_failed"), msg, ExitExternal,
                                     withLogs(details, *logs), *warnings);
    }
    appendHistory(makeEvent(id, rec->name, origin, "enabled", {}, rec->version, "success", {},
                            QStringLiteral("Enabled plugin after install"), *logs),
                  warnings);
    QVariantMap data;
    addDataFields(data, true);
    data.insert("repo", rec->repo);
    data.insert("installUrl", rec->installUrl);
    return ActionResult::success(data, *warnings);
}

// --- disable ----------------------------------------------------------------

ActionResult Engine::disable(const QString &pluginId, const ActionOptions &options) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    CommandLogs logs;
    QStringList warnings;
    LockGuard lock(m_config, !options.dryRun);
    ActionResult lockFailure;
    if (!acquireOrFail(m_config, lock, options.dryRun, &lockFailure))
        return lockFailure;
    return disableInternal(pluginId, options, &logs, &warnings);
}

ActionResult Engine::disableInternal(const QString &pluginId, const ActionOptions &options,
                                     CommandLogs *logs, QStringList *warnings) const
{
    const bool dry = options.dryRun;
    LoadOptions loadOpts;
    loadOpts.allowNetwork = true;
    loadOpts.writeCache = !dry;
    loadOpts.tolerateCatalogMissing = true;
    const MergedState state = loadState(loadOpts);
    *warnings << state.warnings;
    *logs << state.logs;
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     withLogs(state.error.details.toVariantMap(), *logs), *warnings);

    const PluginRecord *rec = findRecord(state, pluginId);
    if (!rec) {
        return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                     QStringLiteral("plugin '%1' was not found in the catalog or locally")
                                         .arg(pluginId),
                                     ExitUsage, withLogs({{"pluginId", pluginId}}, *logs), *warnings);
    }
    const QString id = rec->id;
    const QString origin = rec->origin;
    const bool builtin = rec->builtin;

    auto idempotent = [&](const QString &warning) {
        *warnings << warning;
        QVariantMap data;
        data.insert("action", "disable");
        data.insert("changed", false);
        data.insert("idempotent", true);
        data.insert("pluginId", id);
        data.insert("pluginName", rec->name);
        data.insert("origin", origin);
        data.insert("installed", rec->installed);
        data.insert("enabled", rec->enabled);
        data.insert("state", rec->state);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    };

    if (builtin) {
        if (!rec->installed) {
            return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                         QStringLiteral("built-in plugin '%1' is not reported as installed by the "
                                                        "local plugin discovery; cannot disable it")
                                             .arg(id),
                                         ExitUsage, withLogs({{"pluginId", id}}, *logs), *warnings);
        }
        if (!rec->enabled)
            return idempotent(QStringLiteral("already_disabled: plugin '%1' is already disabled").arg(id));
    } else if (origin == QLatin1String("custom")) {
        if (!rec->installed) {
            return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                         QStringLiteral("plugin '%1' is not installed").arg(id), ExitUsage,
                                         withLogs({{"pluginId", id}, {"origin", origin}}, *logs), *warnings);
        }
        if (!rec->enabled)
            return idempotent(QStringLiteral("already_disabled: plugin '%1' is already disabled").arg(id));
    } else {
        // Official, catalog-listed (not built-in).
        if (!rec->installed)
            return idempotent(QStringLiteral("not_installed: official plugin '%1' is not installed; nothing to "
                                             "disable or uninstall")
                                  .arg(id));
    }

    QString mode;
    QVariantList steps;
    QString confirmMessage;
    if (builtin) {
        mode = QStringLiteral("disable_builtin");
        steps << stepMap("disable", m_config.omarchyBin, {"plugin", "disable", id});
        confirmMessage = QStringLiteral("Disable built-in plugin '%1'? It stays installed and protected; this only "
                                        "turns it off.")
                             .arg(rec->name);
    } else if (origin == QLatin1String("custom")) {
        mode = QStringLiteral("disable_custom_local");
        steps << stepMap("disable", m_config.omarchyBin, {"plugin", "disable", id});
        confirmMessage = QStringLiteral("Disable local plugin '%1'? Only the plugin is disabled with "
                                        "'omarchy plugin disable'; its files at %2 are kept and nothing is deleted.")
                             .arg(rec->name, rec->path);
    } else {
        mode = QStringLiteral("disable_and_uninstall_official");
        if (rec->enabled)
            steps << stepMap("disable", m_config.omarchyBin, {"plugin", "disable", id});
        steps << stepMap("remove", m_config.omarchyBin, {"plugin", "remove", id, "--yes"});
        confirmMessage = QStringLiteral("Disable and uninstall official plugin '%1'? This disables the plugin and "
                                        "runs 'omarchy plugin remove', which deletes the plugin files at %2. "
                                        "Use 'delete' only for custom/local plugins; official plugins are removed "
                                        "through Omarchy.")
                             .arg(rec->name, rec->path);
    }

    QVariantMap plan;
    plan.insert("action", "disable");
    plan.insert("mode", mode);
    plan.insert("pluginId", id);
    plan.insert("pluginName", rec->name);
    plan.insert("origin", origin);
    plan.insert("originReason", rec->originReason);
    plan.insert("installed", rec->installed);
    plan.insert("enabled", rec->enabled);
    plan.insert("builtin", builtin);
    plan.insert("path", rec->path);
    plan.insert("uninstalls", !builtin && origin == QLatin1String("official"));
    plan.insert("keepsFiles", builtin || origin == QLatin1String("custom"));
    plan.insert("steps", steps);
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

    auto baseData = [&]() {
        QVariantMap data;
        data.insert("action", "disable");
        data.insert("mode", mode);
        data.insert("pluginId", id);
        data.insert("pluginName", rec->name);
        data.insert("origin", origin);
        data.insert("changed", true);
        data.insert("idempotent", false);
        return data;
    };

    if (builtin) {
        const CommandResult r = CommandRunner::run("disable", m_config.omarchyBin,
                                                   {"plugin", "disable", id}, logs, 120000);
        if (!r.ok()) {
            const QString err = stderrDetail(r);
            const QString msg = QStringLiteral("failed to disable built-in plugin '%1': %2").arg(id, err);
            appendHistory(makeEvent(id, rec->name, origin, "disabled_builtin", {}, rec->version, "failed",
                                    msg, QStringLiteral("omarchy plugin disable failed"), *logs),
                          warnings);
            QVariantMap details;
            details.insert("pluginId", id);
            details.insert("pluginName", rec->name);
            details.insert("origin", origin);
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("disable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
        appendHistory(makeEvent(id, rec->name, origin, "disabled_builtin", {}, rec->version, "success", {},
                                QStringLiteral("Disabled built-in plugin (kept installed)"), *logs),
                      warnings);
        QVariantMap data = baseData();
        data.insert("installed", true);
        data.insert("enabled", false);
        data.insert("state", "disabled");
        data.insert("filesKept", true);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }

    if (origin == QLatin1String("custom")) {
        const CommandResult r = CommandRunner::run("disable", m_config.omarchyBin,
                                                   {"plugin", "disable", id}, logs, 120000);
        if (!r.ok()) {
            const QString err = stderrDetail(r);
            const QString msg = QStringLiteral("failed to disable local plugin '%1': %2").arg(id, err);
            appendHistory(makeEvent(id, rec->name, origin, "disabled_local", {}, rec->version, "failed",
                                    msg, QStringLiteral("omarchy plugin disable failed; files kept"), *logs),
                          warnings);
            QVariantMap details;
            details.insert("pluginId", id);
            details.insert("pluginName", rec->name);
            details.insert("origin", origin);
            details.insert("path", rec->path);
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("disable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
        appendHistory(makeEvent(id, rec->name, origin, "disabled_local", {}, rec->version, "success", {},
                                QStringLiteral("Disabled local plugin; files kept at %1").arg(rec->path),
                                *logs),
                      warnings);
        QVariantMap data = baseData();
        data.insert("installed", true);
        data.insert("enabled", false);
        data.insert("state", "disabled");
        data.insert("path", rec->path);
        data.insert("filesKept", true);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }

    // Official installed: disable (when enabled), uninstall, verify path gone.
    if (rec->enabled) {
        const CommandResult dis = CommandRunner::run("disable", m_config.omarchyBin,
                                                     {"plugin", "disable", id}, logs, 120000);
        if (!dis.ok()) {
            const QString err = stderrDetail(dis);
            const QString msg = QStringLiteral("failed to disable official plugin '%1': %2; it was not uninstalled")
                                    .arg(id, err);
            appendHistory(makeEvent(id, rec->name, origin, "disabled_and_uninstalled", {}, rec->version,
                                    "failed", msg, QStringLiteral("disable step failed; remove not attempted"),
                                    *logs),
                          warnings);
            QVariantMap details;
            details.insert("pluginId", id);
            details.insert("pluginName", rec->name);
            details.insert("origin", origin);
            details.insert("path", rec->path);
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("disable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
    }
    const CommandResult rem = CommandRunner::run("remove", m_config.omarchyBin,
                                                 {"plugin", "remove", id, "--yes"}, logs, 180000);
    if (!rem.ok()) {
        const QString err = stderrDetail(rem);
        const QString msg = QStringLiteral("failed to uninstall official plugin '%1' with 'omarchy plugin remove': %2")
                                .arg(id, err);
        appendHistory(makeEvent(id, rec->name, origin, "disabled_and_uninstalled", {}, rec->version,
                                "failed", msg, QStringLiteral("omarchy plugin remove failed"), *logs),
                      warnings);
        QVariantMap details;
        details.insert("pluginId", id);
        details.insert("pluginName", rec->name);
        details.insert("origin", origin);
        details.insert("path", rec->path);
        details.insert("enabled", false);
        details.insert("installed", true);
        details.insert("failureOutput", err);
        return ActionResult::failure(QStringLiteral("uninstall_failed"), msg, ExitExternal,
                                     withLogs(details, *logs), *warnings);
    }
    if (!rec->path.isEmpty() && pathPresent(rec->path)) {
        const QString msg = QStringLiteral("'omarchy plugin remove' reported success, but the plugin path still "
                                           "exists: %1")
                                .arg(rec->path);
        appendHistory(makeEvent(id, rec->name, origin, "disabled_and_uninstalled", {}, rec->version,
                                "failed", msg, QStringLiteral("post-uninstall path verification failed"), *logs),
                      warnings);
        QVariantMap details;
        details.insert("pluginId", id);
        details.insert("pluginName", rec->name);
        details.insert("origin", origin);
        details.insert("path", rec->path);
        details.insert("verifiedGone", false);
        return ActionResult::failure(QStringLiteral("uninstall_verification_failed"), msg, ExitExternal,
                                     withLogs(details, *logs), *warnings);
    }
    appendHistory(makeEvent(id, rec->name, origin, "disabled_and_uninstalled", {}, rec->version, "success",
                            {}, QStringLiteral("Disabled and uninstalled; verified %1 is gone").arg(rec->path),
                            *logs),
                  warnings);
    QVariantMap data = baseData();
    data.insert("installed", false);
    data.insert("enabled", false);
    data.insert("state", "not_installed");
    data.insert("removed", true);
    data.insert("verifiedGone", true);
    data.insert("path", rec->path);
    data.insert("logs", logsVariant(*logs));
    return ActionResult::success(data, *warnings);
}

// --- delete -----------------------------------------------------------------

ActionResult Engine::deletePlugin(const QString &pluginId, const ActionOptions &options) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    CommandLogs logs;
    QStringList warnings;
    LockGuard lock(m_config, !options.dryRun);
    ActionResult lockFailure;
    if (!acquireOrFail(m_config, lock, options.dryRun, &lockFailure))
        return lockFailure;
    return deleteInternal(pluginId, options, &logs, &warnings);
}

ActionResult Engine::deleteInternal(const QString &pluginId, const ActionOptions &options,
                                    CommandLogs *logs, QStringList *warnings) const
{
    const bool dry = options.dryRun;
    LoadOptions loadOpts;
    loadOpts.allowNetwork = true;
    loadOpts.writeCache = !dry;
    loadOpts.tolerateCatalogMissing = true;
    const MergedState state = loadState(loadOpts);
    *warnings << state.warnings;
    *logs << state.logs;
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     withLogs(state.error.details.toVariantMap(), *logs), *warnings);

    const PluginRecord *rec = findRecord(state, pluginId);
    if (!rec) {
        return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                     QStringLiteral("plugin '%1' was not found in the catalog or locally")
                                         .arg(pluginId),
                                     ExitUsage, withLogs({{"pluginId", pluginId}}, *logs), *warnings);
    }
    const QString id = rec->id;

    if (rec->builtin || rec->isProtected) {
        return ActionResult::failure(QStringLiteral("protected_plugin"),
                                     QStringLiteral("plugin '%1' is a protected built-in system plugin and can "
                                                    "never be deleted; only disable it")
                                         .arg(id),
                                     ExitUsage,
                                     withLogs({{"pluginId", id}, {"pluginName", rec->name}, {"protected", true},
                                               {"origin", rec->origin}, {"originReason", rec->originReason}},
                                              *logs),
                                     *warnings);
    }
    if (rec->origin != QLatin1String("custom")) {
        return ActionResult::failure(QStringLiteral("official_plugin"),
                                     QStringLiteral("plugin '%1' is an official catalog plugin, not a custom/local "
                                                    "plugin; refusing explicit deletion. Use 'disable' to disable and "
                                                    "uninstall it through Omarchy.")
                                         .arg(id),
                                     ExitUsage,
                                     withLogs({{"pluginId", id}, {"pluginName", rec->name}, {"origin", rec->origin},
                                               {"originReason", rec->originReason}, {"path", rec->path}},
                                              *logs),
                                     *warnings);
    }
    if (!rec->installed) {
        return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                     QStringLiteral("plugin '%1' is not installed; nothing to delete").arg(id),
                                     ExitUsage, withLogs({{"pluginId", id}, {"origin", rec->origin}}, *logs),
                                     *warnings);
    }

    const QString target = childPath(m_config.pluginsDir, id);
    if (QDir::cleanPath(rec->path) != QDir::cleanPath(target) || !isDirectChildOf(rec->path, m_config.pluginsDir)) {
        return ActionResult::failure(QStringLiteral("plugin_path_mismatch"),
                                     QStringLiteral("plugin '%1' lives at %2, which is not the expected direct child "
                                                    "%3 of the plugins directory; refusing to delete an unexpected path")
                                         .arg(id, rec->path, target),
                                     ExitUsage,
                                     withLogs({{"pluginId", id}, {"path", rec->path}, {"expectedPath", target}},
                                              *logs),
                                     *warnings);
    }
    if (!pathPresent(target)) {
        return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                     QStringLiteral("plugin path does not exist: %1").arg(target), ExitUsage,
                                     withLogs({{"pluginId", id}, {"path", target}}, *logs), *warnings);
    }

    const bool isSymlink = pathIsSymlink(target);
    const QFileInfo targetInfo(target);
    const QString symlinkTarget = isSymlink ? targetInfo.symLinkTarget() : QString();
    BackupManager backups(m_config);
    BackupPlan backupPlan = backups.plan(id, rec->name, rec->version, rec->origin, target, isSymlink,
                                         symlinkTarget, QDateTime::currentDateTimeUtc(),
                                         options.plannedBackupPath);

    *warnings << securityWarning();
    *warnings << deleteWarning();

    QVariantMap plan;
    plan.insert("action", "delete");
    plan.insert("mode", "backup_then_delete");
    plan.insert("pluginId", id);
    plan.insert("pluginName", rec->name);
    plan.insert("origin", rec->origin);
    plan.insert("originReason", rec->originReason);
    plan.insert("version", rec->version);
    plan.insert("installed", rec->installed);
    plan.insert("enabled", rec->enabled);
    plan.insert("targetPath", target);
    plan.insert("isSymlink", isSymlink);
    plan.insert("symlinkTarget", symlinkTarget.isEmpty() ? QVariant() : QVariant(symlinkTarget));
    plan.insert("deleteCommand", backupPlan.deleteCommand);
    plan.insert("backupArchive", backupPlan.archivePath.isEmpty() ? QVariant() : QVariant(backupPlan.archivePath));
    plan.insert("plannedBackupPath", backupPlan.archivePath.isEmpty() ? QVariant() : QVariant(backupPlan.archivePath));
    plan.insert("sidecarPath", backupPlan.sidecarPath.isEmpty() ? QVariant() : QVariant(backupPlan.sidecarPath));
    plan.insert("format", backupPlan.format);
    plan.insert("toolsAvailable", backupPlan.toolsAvailable);
    if (!backupPlan.toolError.isEmpty())
        plan.insert("toolError", backupPlan.toolError);
    plan.insert("securityWarning", securityWarning());
    plan.insert("irreversibilityWarning", deleteWarning());

    QVariantList steps;
    if (rec->enabled)
        steps << stepMap("disable", m_config.omarchyBin, {"plugin", "disable", id});
    steps << stepMap("backup", QStringLiteral("tar+xz"),
                     {"-cf", "<tmp>/plugin.tar", "-C", m_config.pluginsDir, "--", id});
    steps << stepMap("delete_local", QStringLiteral("rm"),
                     isSymlink ? QStringList{"-f", "--", target} : QStringList{"-rf", "--", target});
    steps << stepMap("rescan", m_config.shellBin, {"shell", "rescanPlugins"});
    plan.insert("steps", steps);
    plan.insert("backupFormat", backupPlan.format.isEmpty() ? QStringLiteral("tar.xz or 7z")
                                                             : backupPlan.format);
    plan.insert("confirmationMessage",
                QStringLiteral("Permanently delete custom plugin '%1' (origin: %2, version: %3)?\n\n"
                               "1. A backup archive will first be created at %4 (format %5).\n"
                               "   If the backup fails, the plugin is NOT deleted.\n"
                               "2. If enabled, it is disabled with 'omarchy plugin disable %1'.\n"
                               "3. This exact command then deletes it: %6\n"
                               "   Path: %7%8\n\n"
                               "%9\n\n%10")
                    .arg(rec->name, rec->origin, rec->version.isEmpty() ? QStringLiteral("unknown") : rec->version,
                         backupPlan.archivePath.isEmpty() ? QStringLiteral("<unavailable>") : backupPlan.archivePath,
                         backupPlan.format.isEmpty() ? QStringLiteral("<no backup tool available>") : backupPlan.format,
                         backupPlan.deleteCommand, target,
                         isSymlink ? QStringLiteral(" (symlink to %1; only the symlink is removed)").arg(symlinkTarget)
                                   : QString(),
                         deleteWarning(), securityWarning()));

    if (!backupPlan.toolsAvailable) {
        QVariantMap details = plan;
        details.insert("backup_failed", true);
        details.insert("pluginDeleted", false);
        details.insert("archiveCreated", false);
        const QString msg = backupPlan.toolError.isEmpty()
                                ? QStringLiteral("backup tools are unavailable; deletion blocked")
                                : backupPlan.toolError + QStringLiteral("; deletion blocked");
        if (!dry) {
            appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up_and_deleted", {}, rec->version,
                                    "failed", msg,
                                    QStringLiteral("backup tools unavailable; plugin not deleted"), *logs),
                          warnings);
        }
        return ActionResult::failure(QStringLiteral("backup_failed"), msg, ExitBackup,
                                     withLogs(details, *logs), *warnings);
    }

    if (dry) {
        QVariantMap data = plan;
        data.insert("dryRun", true);
        data.insert("changed", false);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }
    if (!options.confirmed) {
        return ActionResult::failure(QStringLiteral("confirmation_required"),
                                     plan.value("confirmationMessage").toString(), ExitUsage,
                                     withLogs(plan, *logs), *warnings);
    }

    // 1. Backup gate.
    const ActionResult backupResult = backups.create(backupPlan, logs);
    *warnings << backupResult.warnings;
    if (!backupResult.ok) {
        const QString msg = QStringLiteral("backup failed, plugin '%1' was not deleted: %2")
                                .arg(id, backupResult.error.message);
        appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up_and_deleted", {}, rec->version,
                                "failed", msg, QStringLiteral("backup failed; plugin not deleted"), *logs),
                      warnings);
        QVariantMap details = plan;
        details.insert("backup_failed", true);
        details.insert("archiveCreated", false);
        details.insert("pluginDeleted", false);
        const QJsonObject bd = backupResult.error.details;
        if (bd.contains("logs"))
            details.insert("backupLogs", bd.value("logs").toArray().toVariantList());
        return ActionResult::failure(QStringLiteral("backup_failed"), msg, ExitBackup,
                                     withLogs(details, *logs), *warnings);
    }
    const QString archivePath = backupResult.data.value("backupArchive").toString();
    const QString format = backupResult.data.value("format").toString();
    const QString sidecarPath = backupResult.data.value("sidecarPath").toString();

    // 2. Disable if enabled.
    if (rec->enabled) {
        const CommandResult dis = CommandRunner::run("disable", m_config.omarchyBin,
                                                     {"plugin", "disable", id}, logs, 120000);
        if (!dis.ok()) {
            const QString err = stderrDetail(dis);
            const QString msg = QStringLiteral("backup succeeded at %1, but disabling plugin '%2' failed: %3; "
                                               "plugin was not deleted")
                                    .arg(archivePath, id, err);
            appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up_and_deleted", archivePath,
                                    rec->version, "failed", msg,
                                    QStringLiteral("backup ok; disable failed; delete skipped"), *logs),
                          warnings);
            QVariantMap details = plan;
            details.insert("backupArchive", archivePath);
            details.insert("archiveCreated", true);
            details.insert("pluginDeleted", false);
            details.insert("failureOutput", err);
            return ActionResult::failure(QStringLiteral("disable_failed"), msg, ExitExternal,
                                         withLogs(details, *logs), *warnings);
        }
    }

    // 3. Delete: unlink symlink only, or remove the plugin directory tree.
    bool removed = false;
    QString removeError;
    const QFileInfo current(target);
    if (current.isSymLink()) {
        removed = QFile::remove(target);
        if (!removed)
            removeError = QStringLiteral("could not unlink symlink %1").arg(target);
    } else if (current.isDir()) {
        QDir dir(target);
        removed = dir.removeRecursively();
        if (!removed)
            removeError = QStringLiteral("could not remove plugin directory %1").arg(target);
    } else if (current.exists()) {
        removed = QFile::remove(target);
        if (!removed)
            removeError = QStringLiteral("could not remove %1").arg(target);
    } else {
        removeError = QStringLiteral("plugin path disappeared before deletion: %1").arg(target);
    }
    if (!removed || pathPresent(target)) {
        if (removeError.isEmpty())
            removeError = QStringLiteral("plugin path still exists after deletion: %1").arg(target);
        const QString msg = QStringLiteral("backup succeeded at %1, but deleting %2 failed: %3")
                                .arg(archivePath, target, removeError);
        appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up_and_deleted", archivePath,
                                rec->version, "failed", msg,
                                QStringLiteral("backup ok; local deletion failed"), *logs),
                      warnings);
        QVariantMap details = plan;
        details.insert("backupArchive", archivePath);
        details.insert("archiveCreated", true);
        details.insert("pluginDeleted", false);
        return ActionResult::failure(QStringLiteral("delete_failed"), msg, ExitExternal,
                                     withLogs(details, *logs), *warnings);
    }

    // 4. Optional shell rescan (non-fatal).
    runRescan(m_config, logs, warnings);

    const QString detail = isSymlink ? QStringLiteral("Backed up symlink '%1' to %2 and unlinked the symlink")
                                           .arg(target, archivePath)
                                     : QStringLiteral("Backed up '%1' to %2 and deleted the plugin directory")
                                           .arg(target, archivePath);
    appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up_and_deleted", archivePath, rec->version,
                            "success", {}, detail, *logs),
                  warnings);

    QVariantMap data = plan;
    data.insert("dryRun", false);
    data.insert("changed", true);
    data.insert("idempotent", false);
    data.insert("backupArchive", archivePath);
    data.insert("sidecarPath", sidecarPath);
    data.insert("format", format);
    data.insert("archiveCreated", true);
    data.insert("deleted", true);
    data.insert("pluginDeleted", true);
    data.insert("installed", false);
    data.insert("enabled", false);
    data.insert("state", "not_installed");
    data.insert("logs", logsVariant(*logs));
    return ActionResult::success(data, *warnings);
}

// --- backup create ----------------------------------------------------------

ActionResult Engine::backupCreate(const QString &pluginId, const ActionOptions &options) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    CommandLogs logs;
    QStringList warnings;
    LockGuard lock(m_config, !options.dryRun);
    ActionResult lockFailure;
    if (!acquireOrFail(m_config, lock, options.dryRun, &lockFailure))
        return lockFailure;
    return backupCreateInternal(pluginId, options, &logs, &warnings);
}

ActionResult Engine::backupCreateInternal(const QString &pluginId, const ActionOptions &options,
                                          CommandLogs *logs, QStringList *warnings) const
{
    const bool dry = options.dryRun;
    LoadOptions loadOpts;
    loadOpts.allowNetwork = true;
    loadOpts.writeCache = !dry;
    loadOpts.tolerateCatalogMissing = true;
    const MergedState state = loadState(loadOpts);
    *warnings << state.warnings;
    *logs << state.logs;
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     withLogs(state.error.details.toVariantMap(), *logs), *warnings);

    const PluginRecord *rec = findRecord(state, pluginId);
    if (!rec) {
        return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                     QStringLiteral("plugin '%1' was not found in the catalog or locally")
                                         .arg(pluginId),
                                     ExitUsage, withLogs({{"pluginId", pluginId}}, *logs), *warnings);
    }
    const QString id = rec->id;
    if (rec->builtin || rec->isProtected) {
        return ActionResult::failure(QStringLiteral("protected_plugin"),
                                     QStringLiteral("plugin '%1' is a protected built-in system plugin; backing it "
                                                    "up is not supported")
                                         .arg(id),
                                     ExitUsage, withLogs({{"pluginId", id}, {"protected", true}}, *logs),
                                     *warnings);
    }
    if (!rec->installed) {
        return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                     QStringLiteral("plugin '%1' is not installed; nothing to back up").arg(id),
                                     ExitUsage, withLogs({{"pluginId", id}}, *logs), *warnings);
    }
    const QString target = childPath(m_config.pluginsDir, id);
    if (QDir::cleanPath(rec->path) != QDir::cleanPath(target) || !isDirectChildOf(rec->path, m_config.pluginsDir)) {
        return ActionResult::failure(QStringLiteral("plugin_path_mismatch"),
                                     QStringLiteral("plugin '%1' lives at %2, not at the expected %3; refusing to "
                                                    "back up an unexpected path")
                                         .arg(id, rec->path, target),
                                     ExitUsage,
                                     withLogs({{"pluginId", id}, {"path", rec->path}, {"expectedPath", target}},
                                              *logs),
                                     *warnings);
    }
    if (!pathPresent(target)) {
        return ActionResult::failure(QStringLiteral("plugin_not_installed"),
                                     QStringLiteral("plugin path does not exist: %1").arg(target), ExitUsage,
                                     withLogs({{"pluginId", id}, {"path", target}}, *logs), *warnings);
    }

    const bool isSymlink = pathIsSymlink(target);
    const QFileInfo targetInfo(target);
    const QString symlinkTarget = isSymlink ? targetInfo.symLinkTarget() : QString();
    BackupManager backups(m_config);
    const BackupPlan backupPlan = backups.plan(id, rec->name, rec->version, rec->origin, target, isSymlink,
                                               symlinkTarget, QDateTime::currentDateTimeUtc(),
                                               options.plannedBackupPath);

    QVariantMap plan;
    plan.insert("action", "backup_create");
    plan.insert("mode", "backup_only");
    plan.insert("pluginId", id);
    plan.insert("pluginName", rec->name);
    plan.insert("origin", rec->origin);
    plan.insert("originReason", rec->originReason);
    plan.insert("version", rec->version);
    plan.insert("targetPath", target);
    plan.insert("isSymlink", isSymlink);
    plan.insert("symlinkTarget", symlinkTarget.isEmpty() ? QVariant() : QVariant(symlinkTarget));
    plan.insert("backupArchive", backupPlan.archivePath.isEmpty() ? QVariant() : QVariant(backupPlan.archivePath));
    plan.insert("sidecarPath", backupPlan.sidecarPath.isEmpty() ? QVariant() : QVariant(backupPlan.sidecarPath));
    plan.insert("format", backupPlan.format);
    plan.insert("toolsAvailable", backupPlan.toolsAvailable);
    if (!backupPlan.toolError.isEmpty())
        plan.insert("toolError", backupPlan.toolError);
    plan.insert("confirmationMessage", QStringLiteral("Back up plugin '%1' to %2 (format %3)? Files are not changed.")
                                           .arg(rec->name,
                                                backupPlan.archivePath.isEmpty() ? QStringLiteral("<unavailable>")
                                                                                 : backupPlan.archivePath,
                                                backupPlan.format));

    if (!backupPlan.toolsAvailable) {
        QVariantMap details = plan;
        details.insert("backup_failed", true);
        details.insert("archiveCreated", false);
        const QString msg = backupPlan.toolError.isEmpty()
                                ? QStringLiteral("backup tools are unavailable")
                                : backupPlan.toolError;
        if (!dry)
            appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up", {}, rec->version, "failed", msg,
                                    QStringLiteral("backup tools unavailable"), *logs),
                          warnings);
        return ActionResult::failure(QStringLiteral("backup_failed"), msg, ExitBackup,
                                     withLogs(details, *logs), *warnings);
    }
    if (dry) {
        QVariantMap data = plan;
        data.insert("dryRun", true);
        data.insert("changed", false);
        data.insert("logs", logsVariant(*logs));
        return ActionResult::success(data, *warnings);
    }

    const ActionResult backupResult = backups.create(backupPlan, logs);
    *warnings << backupResult.warnings;
    if (!backupResult.ok) {
        const QString msg = QStringLiteral("backup of plugin '%1' failed: %2").arg(id, backupResult.error.message);
        appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up", {}, rec->version, "failed", msg,
                                QStringLiteral("backup create failed"), *logs),
                      warnings);
        QVariantMap details = plan;
        details.insert("backup_failed", true);
        details.insert("archiveCreated", false);
        return ActionResult::failure(QStringLiteral("backup_failed"), msg, ExitBackup,
                                     withLogs(details, *logs), *warnings);
    }
    const QString archivePath = backupResult.data.value("backupArchive").toString();
    const QString format = backupResult.data.value("format").toString();
    const QString sidecarPath = backupResult.data.value("sidecarPath").toString();
    appendHistory(makeEvent(id, rec->name, rec->origin, "backed_up", archivePath, rec->version, "success",
                            {}, QStringLiteral("Backed up '%1' to %2").arg(target, archivePath), *logs),
                  warnings);

    QVariantMap data = plan;
    data.insert("dryRun", false);
    data.insert("changed", true);
    data.insert("idempotent", false);
    data.insert("archiveCreated", true);
    data.insert("backupArchive", archivePath);
    data.insert("archivePath", archivePath);
    data.insert("sidecarPath", sidecarPath);
    data.insert("format", format);
    data.insert("metadata", backupResult.data.value("metadata"));
    data.insert("logs", logsVariant(*logs));
    return ActionResult::success(data, *warnings);
}

} // namespace opm
