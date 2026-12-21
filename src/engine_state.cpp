#include "engine.h"

#include "commandrunner.h"
#include "jsonstore.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>

namespace opm {

namespace {

bool matchesSearchTokens(const PluginRecord &r, const QString &searchLower)
{
    if (searchLower.isEmpty())
        return true;
    // Whitespace separates AND-ed tokens; every token must appear in a
    // searchable field.
    const QStringList tokens = searchLower.split(' ', Qt::SkipEmptyParts);
    const QString haystack = QStringList{r.id, r.name, r.description, r.author, r.repo,
                                         r.category, r.kind, r.kinds.join(' '), r.tags.join(' '),
                                         r.version, r.catalogVersion, r.origin}
                                 .join('\n')
                                 .toLower();
    for (const QString &token : tokens)
        if (!haystack.contains(token))
            return false;
    return true;
}

QString normalizedStateFilter(const QString &stateFilter)
{
    return stateFilter.trimmed().toLower();
}

} // namespace

QString Engine::securityWarning()
{
    return QStringLiteral(
        "Security warning: Omarchy plugins are third-party code that runs with your user privileges and "
        "can execute commands, read files and change your desktop. Only install or enable a plugin if "
        "you trust its author and have reviewed its source repository.");
}

QVariantMap Counts::toVariantMap() const
{
    QVariantMap m;
    m.insert("total", total);
    m.insert("official", official);
    m.insert("custom", custom);
    m.insert("installed", installed);
    m.insert("enabled", enabled);
    m.insert("disabled", disabled);
    m.insert("notInstalled", notInstalled);
    m.insert("builtin", builtin);
    m.insert("customLocal", customLocal);
    return m;
}

Counts Engine::computeCounts(const QVector<PluginRecord> &records)
{
    Counts c;
    c.total = records.size();
    for (const PluginRecord &r : records) {
        if (r.origin == "official")
            ++c.official;
        else if (r.origin == "custom")
            ++c.custom;
        if (r.installed)
            ++c.installed;
        if (r.state == "enabled")
            ++c.enabled;
        else if (r.state == "disabled")
            ++c.disabled;
        else if (r.state == "not_installed")
            ++c.notInstalled;
        if (r.builtin)
            ++c.builtin;
        if (r.origin == "custom" && (r.local || r.installed))
            ++c.customLocal;
    }
    return c;
}

bool Engine::recordMatchesSearch(const PluginRecord &record, const QString &searchLower)
{
    return matchesSearchTokens(record, searchLower.trimmed().toLower());
}

bool Engine::recordMatchesOrigin(const PluginRecord &record, const QString &originFilter)
{
    const QString f = originFilter.trimmed().toLower();
    if (f.isEmpty() || f == "all")
        return true;
    if (f == "official" || f == "custom")
        return record.origin == f;
    return false;
}

bool Engine::recordMatchesState(const PluginRecord &record, const QString &stateFilter)
{
    const QString f = normalizedStateFilter(stateFilter);
    if (f.isEmpty() || f == "all")
        return true;
    if (f == "enabled")
        return record.state == "enabled";
    if (f == "disabled")
        return record.state == "disabled";
    if (f == "not_installed" || f == "notinstalled" || f == "not-installed")
        return !record.installed;
    if (f == "installed")
        return record.installed;
    if (f == "custom" || f == "custom_local")
        return record.origin == "custom";
    if (f == "official")
        return record.origin == "official";
    return false;
}

Engine::OriginDecision Engine::detectOrigin(const PluginRecord &record, const CatalogEntry *catalogEntry,
                                             const LocalPlugin *localPlugin,
                                             const QMap<QString, OriginOverride> &overrides)
{
    OriginDecision d;
    // 1. Protected first-party system plugins always stay official and are
    // checked before explicit overrides so they can never be removed.
    if (record.builtin) {
        d.origin = QStringLiteral("official");
        d.reason = QStringLiteral("builtin");
        d.builtin = true;
        return d;
    }
    // 2. Explicit user override wins.
    const auto overrideIt = overrides.constFind(record.id);
    if (overrideIt != overrides.constEnd() && !overrideIt.value().origin.isEmpty()) {
        d.origin = overrideIt.value().origin;
        d.reason = QStringLiteral("explicit_override");
        return d;
    }
    // 3. Local plugin not listed in the official catalog.
    if (!catalogEntry) {
        d.origin = QStringLiteral("custom");
        d.reason = QStringLiteral("not_in_catalog");
        return d;
    }
    // 4. Catalog-listed plugin but locally modified layout.
    if (localPlugin && localPlugin->installed()) {
        if (localPlugin->isSymlink) {
            d.origin = QStringLiteral("custom");
            d.reason = QStringLiteral("symlink");
            return d;
        }
        const QString catalogRepo = normalizeRepoUrl(catalogEntry->repo);
        const QString localRemote = normalizeRepoUrl(localPlugin->gitRemote);
        if (!localPlugin->gitRemote.trimmed().isEmpty() && !catalogRepo.isEmpty()
            && localRemote != catalogRepo) {
            d.origin = QStringLiteral("custom");
            d.reason = QStringLiteral("remote_mismatch");
            return d;
        }
        if (!localPlugin->hasGit) {
            d.origin = QStringLiteral("custom");
            d.reason = QStringLiteral("unmanaged_local");
            return d;
        }
        if (!localRemote.isEmpty() && localRemote == catalogRepo) {
            d.origin = QStringLiteral("official");
            d.reason = QStringLiteral("remote_match");
            return d;
        }
    }
    d.origin = QStringLiteral("official");
    d.reason = QStringLiteral("catalog_listed");
    return d;
}

QString Engine::validatedInstallUrl(const CatalogEntry &entry, QString *error)
{
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return QString();
    };
    if (!entry.installAvailable)
        return fail(QStringLiteral("catalog marks this plugin as not installable over the network (status: %1)")
                        .arg(entry.status.isEmpty() ? QStringLiteral("manual setup") : entry.status));
    if (entry.builtIn || entry.sourceType == QLatin1String("builtin"))
        return fail(QStringLiteral("built-in system plugins are never installed from the web"));

    const QString repo = entry.repo.trimmed();
    const QString normalizedRepo = normalizeRepoUrl(repo);
    if (repo.isEmpty() || normalizedRepo.isEmpty())
        return fail(QStringLiteral("catalog entry has no repository URL"));

    QString candidate;
    const QString installCommand = entry.installCommand.trimmed();
    if (!installCommand.isEmpty()) {
        const QStringList tokens = installCommand.split(' ', Qt::SkipEmptyParts);
        if (tokens.size() < 4 || tokens.at(0) != QLatin1String("omarchy")
            || tokens.at(1) != QLatin1String("plugin") || tokens.at(2) != QLatin1String("add"))
            return fail(QStringLiteral("catalog install command is not an 'omarchy plugin add <url>' command"));
        candidate = tokens.at(3);
        if (!isSafeGitUrl(candidate))
            return fail(QStringLiteral("catalog install URL is not a safe git URL: %1").arg(candidate));
        if (normalizeRepoUrl(candidate) != normalizedRepo)
            return fail(QStringLiteral("catalog install URL '%1' does not match catalog repository '%2'")
                            .arg(candidate, repo));
        return candidate;
    }

    if (!isSafeGitUrl(repo))
        return fail(QStringLiteral("catalog repository URL is not a safe git URL: %1").arg(repo));
    candidate = repo;
    if (!candidate.endsWith(QLatin1String(".git"), Qt::CaseInsensitive))
        candidate += QStringLiteral(".git");
    if (!isSafeGitUrl(candidate) || normalizeRepoUrl(candidate) != normalizedRepo)
        return fail(QStringLiteral("could not derive a safe install URL from repository '%1'").arg(repo));
    return candidate;
}

MergedState Engine::loadState(const LoadOptions &options) const
{
    MergedState state;
    CatalogService catalogService(m_config);
    const CatalogLoadResult catalog = catalogService.load(options.forceRefresh, options.allowNetwork,
                                                           options.writeCache,
                                                           options.tolerateCatalogMissing);
    state.warnings = catalog.warnings;
    state.catalogMeta = catalog.meta;
    if (!catalog.ok) {
        state.ok = false;
        state.error = catalog.error;
        state.exitCode = catalog.exitCode == ExitOk ? ExitExternal : catalog.exitCode;
        return state;
    }

    LocalScanResult local = LocalScanner(m_config).scan(&state.logs);
    state.warnings << local.warnings;

    OriginStore originStore(m_config);
    QMap<QString, OriginOverride> overrides;
    QString originError;
    if (!originStore.read(&overrides, &originError)) {
        state.ok = false;
        state.error.code = QStringLiteral("origins_invalid");
        state.error.message = QStringLiteral("cannot use origins file %1: %2")
                                  .arg(m_config.originsPath(), originError);
        state.error.details = QJsonObject{{"path", m_config.originsPath()}};
        state.exitCode = ExitExternal;
        return state;
    }
    for (const QString &ignored : options.ignoreOverrideIds)
        overrides.remove(ignored);

    QMap<QString, CatalogEntry> catalogById;
    for (const CatalogEntry &entry : catalog.entries)
        catalogById.insert(entry.id, entry);

    QSet<QString> emitted;
    auto buildRecord = [&](const CatalogEntry *entry, const LocalPlugin *lp) -> PluginRecord {
        PluginRecord r;
        const bool hasCatalog = entry != nullptr;
        const bool installed = lp && lp->installed();
        r.id = hasCatalog ? entry->id : lp->id;

        r.builtin = (hasCatalog && (entry->builtIn || entry->sourceType == QLatin1String("builtin")))
                    || (installed && lp
                        && (lp->firstParty
                            || QDir::cleanPath(lp->path).startsWith(QStringLiteral("/usr/share/omarchy/"))));
        r.isProtected = r.builtin;

        r.name = hasCatalog ? entry->name : QString();
        if (r.name.isEmpty() && lp && !lp->name.isEmpty())
            r.name = lp->name;
        if (r.name.isEmpty())
            r.name = r.id;

        r.description = hasCatalog ? entry->description : QString();
        if (r.description.isEmpty() && lp)
            r.description = lp->description;

        r.catalogVersion = hasCatalog ? entry->version : QString();
        r.version = installed ? (lp ? lp->version : QString()) : QString();
        if (r.version.isEmpty())
            r.version = r.catalogVersion;

        r.author = hasCatalog ? entry->author : QString();
        if (r.author.isEmpty() && lp)
            r.author = lp->author;

        r.repo = hasCatalog ? entry->repo : QString();
        if (lp) {
            if (r.repo.isEmpty())
                r.repo = !lp->gitRemote.isEmpty() ? lp->gitRemote : lp->homepage;
        }

        r.installed = installed;
        r.enabled = installed && lp && lp->enabled;
        r.active = installed && lp && lp->active;
        r.state = r.enabled ? QStringLiteral("enabled")
                            : (installed ? QStringLiteral("disabled") : QStringLiteral("not_installed"));
        r.local = installed && lp && lp->inPluginsDir;

        if (lp) {
            r.path = lp->path;
            r.isSymlink = installed && lp->isSymlink;
            r.symlinkTarget = installed && lp->isSymlink ? lp->symlinkTarget : QString();
            r.gitRemote = installed ? lp->gitRemote : QString();
            r.canDisable = installed && lp->canDisable;
            r.kinds = lp->kinds;
            r.discovered = installed && lp->discovered;
            r.clonedFrom = installed ? lp->clonedFrom : QString();
            if (lp->manifestValid)
                r.manifestPath = lp->manifestPath;
        }
        if (hasCatalog) {
            r.kind = entry->kind;
            r.category = entry->category;
            r.license = entry->license;
            r.tags = entry->tags;
            r.installAvailable = entry->installAvailable;
            r.installCommand = entry->installCommand;
            r.stars = entry->stars;
            r.updatedAt = entry->updatedAt;
            r.sourceType = entry->sourceType;
            if (r.manifestPath.isEmpty())
                r.manifestPath = entry->manifestPath;
            r.catalogListed = true;
            if (entry->installAvailable && !r.builtin) {
                QString urlError;
                r.installUrl = validatedInstallUrl(*entry, &urlError);
                r.installUrlError = urlError;
            }
        } else {
            r.installAvailable = false;
            r.catalogListed = false;
        }
        if (r.kind.isEmpty())
            r.kind = LocalScanner::deriveKindLabel(r.kinds);
        if (r.category.isEmpty() && r.builtin)
            r.category = QStringLiteral("Built-in");
        if (r.license.isEmpty() && lp)
            r.license = lp->license;

        const OriginDecision decision = detectOrigin(r, entry, lp, overrides);
        r.origin = decision.origin;
        r.originReason = decision.reason;
        r.builtin = decision.builtin || r.builtin;
        r.isProtected = r.builtin;
        return r;
    };

    state.records.reserve(catalogById.size() + local.byId.size());
    const QSet<QString> localOnlyCandidates = [&] {
        QSet<QString> s;
        for (auto it = local.byId.constBegin(); it != local.byId.constEnd(); ++it)
            if (!catalogById.contains(it.key()) && it.value().installed())
                s.insert(it.key());
        return s;
    }();

    // Catalog order first (all official catalog entries, installed or not).
    for (const CatalogEntry &entry : catalog.entries) {
        if (emitted.contains(entry.id))
            continue;
        emitted.insert(entry.id);
        const LocalPlugin *lp = local.byId.contains(entry.id) ? &local.byId[entry.id] : nullptr;
        state.records.append(buildRecord(&entry, lp));
    }
    // Local plugins not present in the catalog, sorted by id for determinism.
    QStringList localOnlyIds(localOnlyCandidates.constBegin(), localOnlyCandidates.constEnd());
    localOnlyIds.sort();
    for (const QString &id : localOnlyIds) {
        if (emitted.contains(id))
            continue;
        emitted.insert(id);
        const LocalPlugin *lp = &local.byId[id];
        state.records.append(buildRecord(nullptr, lp));
    }
    return state;
}

ActionResult Engine::catalogList(bool forceRefresh, const QString &search, const QString &originFilter,
                                 const QString &stateFilter, int limit, int offset, bool writeCache) const
{
    if (limit < 0)
        return ActionResult::failure(QStringLiteral("invalid_argument"),
                                     QStringLiteral("limit must be 0 (all) or a positive number"), ExitUsage);
    if (offset < 0)
        return ActionResult::failure(QStringLiteral("invalid_argument"),
                                     QStringLiteral("offset must be zero or positive"), ExitUsage);
    const QString originNorm = originFilter.trimmed().toLower();
    if (!originNorm.isEmpty() && originNorm != "all" && originNorm != "official" && originNorm != "custom")
        return ActionResult::failure(QStringLiteral("invalid_argument"),
                                     QStringLiteral("unknown origin filter '%1' (expected official or custom)")
                                         .arg(originFilter),
                                     ExitUsage);
    const QString stateNorm = normalizedStateFilter(stateFilter);
    static const QStringList stateFilters{"", "all", "enabled", "disabled", "not_installed",
                                          "notinstalled", "not-installed", "installed", "custom",
                                          "custom_local", "official"};
    if (!stateFilters.contains(stateNorm))
        return ActionResult::failure(QStringLiteral("invalid_argument"),
                                     QStringLiteral("unknown state filter '%1'").arg(stateFilter),
                                     ExitUsage);

    LoadOptions options;
    options.forceRefresh = forceRefresh;
    options.allowNetwork = true;
    options.writeCache = writeCache;
    options.tolerateCatalogMissing = false;
    const MergedState state = loadState(options);
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     state.error.details.toVariantMap(), state.warnings);

    const QString searchLower = search.trimmed().toLower();
    QVector<PluginRecord> filtered;
    filtered.reserve(state.records.size());
    for (const PluginRecord &r : state.records) {
        if (!recordMatchesOrigin(r, originNorm))
            continue;
        if (!recordMatchesState(r, stateNorm))
            continue;
        if (!matchesSearchTokens(r, searchLower))
            continue;
        filtered.append(r);
    }
    const int total = filtered.size();
    const int start = qMin(offset, total);
    const int end = limit == 0 ? total : qMin(total, start + limit);
    QVariantList items;
    for (int i = start; i < end; ++i)
        items.append(filtered.at(i).toVariantMap());

    QVariantMap data;
    data.insert("items", items);
    data.insert("total", total);
    data.insert("returned", items.size());
    data.insert("limit", limit);
    data.insert("offset", offset);
    data.insert("counts", computeCounts(state.records).toVariantMap());
    data.insert("catalog", state.catalogMeta.toVariantMap());
    data.insert("logs", logsToJson(state.logs).toVariantList());
    return ActionResult::success(data, state.warnings);
}

ActionResult Engine::status(const QString &pluginId) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    LoadOptions options;
    options.tolerateCatalogMissing = true;
    const MergedState state = loadState(options);
    if (!state.ok)
        return ActionResult::failure(state.error.code, state.error.message, state.exitCode,
                                     state.error.details.toVariantMap(), state.warnings);
    for (const PluginRecord &r : state.records) {
        if (r.id != pluginId)
            continue;
        QVariantMap data = r.toVariantMap();
        data.insert("catalog", state.catalogMeta.toVariantMap());
        data.insert("logs", logsToJson(state.logs).toVariantList());
        return ActionResult::success(data, state.warnings);
    }
    return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                 QStringLiteral("plugin '%1' was not found in the catalog or locally").arg(pluginId),
                                 ExitUsage, {{"pluginId", pluginId}}, state.warnings);
}

ActionResult Engine::historyList(int limit) const
{
    if (limit < 0)
        return ActionResult::failure(QStringLiteral("invalid_argument"),
                                     QStringLiteral("limit must be 0 (all) or a positive number"), ExitUsage);
    HistoryStore store(m_config);
    QVector<HistoryEvent> events;
    QString error;
    if (!store.read(&events, &error))
        return ActionResult::failure(QStringLiteral("io_error"),
                                     QStringLiteral("cannot read history at %1: %2")
                                         .arg(m_config.historyPath(), error),
                                     ExitExternal, {{"path", m_config.historyPath()}});
    const int total = events.size();
    const int count = limit == 0 ? total : qMin(limit, total);
    QVariantList items;
    items.reserve(count);
    for (int i = 0; i < count; ++i)
        items.append(events.at(i).toJson().toVariantMap());
    QVariantMap data;
    data.insert("events", items);
    data.insert("total", total);
    data.insert("returned", items.size());
    data.insert("limit", limit);
    return ActionResult::success(data);
}

ActionResult Engine::setOrigin(const QString &pluginId, const QString &originIn, bool dryRun) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);
    const QString origin = originIn.trimmed().toLower();
    if (origin != "custom" && origin != "official")
        return ActionResult::failure(QStringLiteral("invalid_origin"),
                                     QStringLiteral("origin must be 'custom' or 'official', got '%1'").arg(originIn),
                                     ExitUsage);

    LockGuard lock(m_config, !dryRun);
    if (!dryRun) {
        QString lockError, lockCode;
        if (!lock.acquire(&lockError, &lockCode))
            return ActionResult::failure(lockCode.isEmpty() ? QStringLiteral("lock_busy") : lockCode,
                                         lockError, ExitExternal,
                                         {{"lockPath", m_config.lockPath()}});
    }

    OriginStore store(m_config);
    QMap<QString, OriginOverride> overrides;
    QString readError;
    if (!store.read(&overrides, &readError))
        return ActionResult::failure(QStringLiteral("origins_invalid"),
                                     QStringLiteral("cannot read origins file %1: %2")
                                         .arg(m_config.originsPath(), readError),
                                     ExitExternal, {{"path", m_config.originsPath()}});

    // Scan to make sure the plugin exists, and to report its detected origin,
    // built-in protection and effective origin without the current override.
    // The scan never writes state; on dry-run the catalog cache is not written.
    LoadOptions loadOpts;
    loadOpts.allowNetwork = true;
    loadOpts.writeCache = !dryRun;
    loadOpts.tolerateCatalogMissing = true;
    loadOpts.ignoreOverrideIds << pluginId;
    const MergedState state = loadState(loadOpts);

    QString pluginName = pluginId;
    QString detectedOrigin;
    QString detectedReason;
    bool builtin = false;
    bool found = false;
    for (const PluginRecord &r : state.records) {
        if (r.id != pluginId)
            continue;
        found = true;
        pluginName = r.name;
        detectedOrigin = r.origin;
        detectedReason = r.originReason;
        builtin = r.builtin;
        break;
    }
    if (!found) {
        return ActionResult::failure(QStringLiteral("plugin_not_found"),
                                     QStringLiteral("plugin '%1' was not found in the catalog or locally; cannot set "
                                                    "its origin")
                                         .arg(pluginId),
                                     ExitUsage, {{"pluginId", pluginId}, {"logs", logsToJson(state.logs).toVariantList()}},
                                     state.warnings);
    }

    const auto existing = overrides.constFind(pluginId);
    const bool hadOverride = existing != overrides.constEnd();
    const QString previousOverride = hadOverride ? existing.value().origin : QString();

    const QString previousEffectiveOrigin = builtin ? QStringLiteral("official")
                                                    : (hadOverride ? previousOverride : detectedOrigin);
    const QString previousEffectiveReason = builtin ? QStringLiteral("builtin")
                                                    : (hadOverride ? QStringLiteral("explicit_override") : detectedReason);

    const bool overrideChanged = previousOverride != origin;
    bool stored = false;
    QStringList warnings = state.warnings;
    if (overrideChanged && !dryRun) {
        OriginOverride ov;
        ov.origin = origin;
        ov.updatedAt = isoNowUtc();
        overrides.insert(pluginId, ov);
        QString writeError;
        if (!store.write(overrides, &writeError))
            return ActionResult::failure(QStringLiteral("io_error"),
                                         QStringLiteral("cannot write origins file %1: %2")
                                             .arg(m_config.originsPath(), writeError),
                                         ExitExternal, {{"path", m_config.originsPath()}});
        stored = true;
    } else if (overrideChanged && dryRun) {
        stored = false;
    }

    const QString newOverride = builtin && dryRun ? previousOverride : origin;
    if (builtin) {
        warnings << QStringLiteral("builtin_protected: %1 is a built-in Omarchy plugin and always stays "
                                   "official and protected, so the stored override has no effect")
                        .arg(pluginId);
    }
    if (!overrideChanged)
        warnings << QStringLiteral("override_unchanged: origin override for %1 is already %2")
                        .arg(pluginId, origin);

    // Effective origin after this call (for dry-run preview and response).
    QString effectiveOrigin;
    QString effectiveReason;
    if (builtin) {
        effectiveOrigin = QStringLiteral("official");
        effectiveReason = QStringLiteral("builtin");
    } else if (overrideChanged) {
        effectiveOrigin = origin;
        effectiveReason = QStringLiteral("explicit_override");
    } else {
        effectiveOrigin = previousEffectiveOrigin;
        effectiveReason = previousEffectiveReason;
    }

    QVariantMap data;
    data.insert("action", "origin_set");
    data.insert("dryRun", dryRun);
    data.insert("pluginId", pluginId);
    data.insert("pluginName", pluginName);
    data.insert("found", found);
    data.insert("builtin", builtin);
    data.insert("origin", origin);
    data.insert("override", origin);
    data.insert("previousOverride", previousOverride.isEmpty() ? QVariant() : QVariant(previousOverride));
    data.insert("changed", overrideChanged);
    data.insert("overrideChanged", overrideChanged);
    data.insert("overrideStored", stored);
    data.insert("detectedOrigin", detectedOrigin.isEmpty() ? QVariant() : QVariant(detectedOrigin));
    data.insert("detectedOriginReason", detectedReason.isEmpty() ? QVariant() : QVariant(detectedReason));
    data.insert("previousEffectiveOrigin",
                previousEffectiveOrigin.isEmpty() ? QVariant() : QVariant(previousEffectiveOrigin));
    data.insert("previousEffectiveOriginReason",
                previousEffectiveReason.isEmpty() ? QVariant() : QVariant(previousEffectiveReason));
    data.insert("effectiveOrigin", effectiveOrigin.isEmpty() ? QVariant() : QVariant(effectiveOrigin));
    data.insert("effectiveOriginReason", effectiveReason.isEmpty() ? QVariant() : QVariant(effectiveReason));
    return ActionResult::success(data, warnings);
}

ActionResult Engine::clearOrigin(const QString &pluginId, bool dryRun) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);

    LockGuard lock(m_config, !dryRun);
    if (!dryRun) {
        QString lockError, lockCode;
        if (!lock.acquire(&lockError, &lockCode))
            return ActionResult::failure(lockCode.isEmpty() ? QStringLiteral("lock_busy") : lockCode,
                                         lockError, ExitExternal,
                                         {{"lockPath", m_config.lockPath()}});
    }

    OriginStore store(m_config);
    QMap<QString, OriginOverride> overrides;
    QString readError;
    if (!store.read(&overrides, &readError))
        return ActionResult::failure(QStringLiteral("origins_invalid"),
                                     QStringLiteral("cannot read origins file %1: %2")
                                         .arg(m_config.originsPath(), readError),
                                     ExitExternal, {{"path", m_config.originsPath()}});

    const bool hadOverride = overrides.contains(pluginId);
    const QString previousOverride = hadOverride ? overrides.value(pluginId).origin : QString();
    QStringList warnings;
    bool stored = false;
    if (hadOverride && !dryRun) {
        overrides.remove(pluginId);
        QString writeError;
        if (!store.write(overrides, &writeError))
            return ActionResult::failure(QStringLiteral("io_error"),
                                         QStringLiteral("cannot write origins file %1: %2")
                                             .arg(m_config.originsPath(), writeError),
                                         ExitExternal, {{"path", m_config.originsPath()}});
        stored = true;
    }
    if (!hadOverride)
        warnings << QStringLiteral("no_override: plugin '%1' has no explicit origin override").arg(pluginId);

    LoadOptions loadOpts;
    loadOpts.allowNetwork = false;
    loadOpts.writeCache = false;
    loadOpts.tolerateCatalogMissing = true;
    loadOpts.ignoreOverrideIds << pluginId;
    const MergedState state = loadState(loadOpts);
    warnings << state.warnings;

    QString pluginName = pluginId;
    QString detectedOrigin;
    QString detectedReason;
    bool builtin = false;
    for (const PluginRecord &r : state.records) {
        if (r.id != pluginId)
            continue;
        pluginName = r.name;
        detectedOrigin = r.origin;
        detectedReason = r.originReason;
        builtin = r.builtin;
        break;
    }
    const QString previousEffectiveOrigin = builtin ? QStringLiteral("official")
                                                    : (hadOverride ? previousOverride : detectedOrigin);
    const QString previousEffectiveReason = builtin ? QStringLiteral("builtin")
                                                    : (hadOverride ? QStringLiteral("explicit_override") : detectedReason);
    const QString effectiveOrigin = builtin ? QStringLiteral("official") : detectedOrigin;
    const QString effectiveReason = builtin ? QStringLiteral("builtin") : detectedReason;

    QVariantMap data;
    data.insert("action", "origin_clear");
    data.insert("dryRun", dryRun);
    data.insert("pluginId", pluginId);
    data.insert("pluginName", pluginName);
    data.insert("builtin", builtin);
    data.insert("override", QVariant());
    data.insert("previousOverride", previousOverride.isEmpty() ? QVariant() : QVariant(previousOverride));
    data.insert("changed", hadOverride);
    data.insert("overrideChanged", hadOverride);
    data.insert("overrideStored", stored);
    data.insert("detectedOrigin", detectedOrigin.isEmpty() ? QVariant() : QVariant(detectedOrigin));
    data.insert("detectedOriginReason", detectedReason.isEmpty() ? QVariant() : QVariant(detectedReason));
    data.insert("previousEffectiveOrigin",
                previousEffectiveOrigin.isEmpty() ? QVariant() : QVariant(previousEffectiveOrigin));
    data.insert("previousEffectiveOriginReason",
                previousEffectiveReason.isEmpty() ? QVariant() : QVariant(previousEffectiveReason));
    data.insert("effectiveOrigin", effectiveOrigin.isEmpty() ? QVariant() : QVariant(effectiveOrigin));
    data.insert("effectiveOriginReason", effectiveReason.isEmpty() ? QVariant() : QVariant(effectiveReason));
    return ActionResult::success(data, warnings);
}

ActionResult Engine::planReenable(const QString &pluginId) const
{
    if (!isValidPluginId(pluginId))
        return ActionResult::failure(QStringLiteral("invalid_plugin_id"),
                                     QStringLiteral("invalid plugin id: %1").arg(pluginId), ExitUsage);

    LoadOptions options;
    options.allowNetwork = true;
    options.writeCache = false; // planning is side-effect free
    options.tolerateCatalogMissing = true;
    const MergedState state = loadState(options);
    const PluginRecord *record = nullptr;
    for (const PluginRecord &r : state.records) {
        if (r.id == pluginId) {
            record = &r;
            break;
        }
    }

    ActionResult enablePlan;
    bool triedEnable = false;
    if (record && (record->installed || record->builtin || record->origin == QLatin1String("official"))) {
        ActionOptions opt;
        opt.dryRun = true;
        enablePlan = enable(pluginId, opt);
        triedEnable = true;
        if (enablePlan.ok)
            return enablePlan;
        // If the plugin cannot be installed from the catalog (custom local
        // re-enabled or an official plugin without web install), fall back to
        // an existing backup archive.
        if (enablePlan.error.code != QLatin1String("custom_not_installed")
            && enablePlan.error.code != QLatin1String("install_unavailable"))
            return enablePlan;
    }

    // Look for the newest usable backup archive for this plugin.
    QDir dir(m_config.backupDir);
    QStringList candidates;
    if (dir.exists()) {
        const QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &fi : files) {
            const QString name = fi.fileName();
            if (name.endsWith(".meta.json"))
                continue;
            const QString format = BackupManager::formatForArchive(name);
            if (format.isEmpty())
                continue;
            if (BackupManager::derivePluginId(name) == pluginId)
                candidates << fi.absoluteFilePath();
        }
        // Newest first. File names within the same second get a "-2", "-3"
        // collision suffix: the larger suffix is newer, while a plain name is
        // older than any suffixed one. Compare parsed timestamps+suffixes when
        // possible, falling back to the file name.
        struct ArchiveKey {
            QString timestamp;
            int sequence = 1;
        };
        auto keyFor = [](const QString &path) {
            ArchiveKey k;
            static const QRegularExpression re(QStringLiteral("-(\\d{8}T\\d{6}Z)(?:-(\\d+))?\\.(?:tar\\.xz|7z)$"));
            const QRegularExpressionMatch m = re.match(QFileInfo(path).fileName());
            if (m.hasMatch()) {
                k.timestamp = m.captured(1);
                if (!m.captured(2).isEmpty())
                    k.sequence = m.captured(2).toInt();
            }
            return k;
        };
        std::sort(candidates.begin(), candidates.end(), [&](const QString &a, const QString &b) {
            const ArchiveKey ka = keyFor(a);
            const ArchiveKey kb = keyFor(b);
            if (ka.timestamp != kb.timestamp)
                return ka.timestamp > kb.timestamp;
            if (ka.sequence != kb.sequence)
                return ka.sequence > kb.sequence;
            return a > b;
        });
    }
    if (candidates.isEmpty()) {
        if (triedEnable)
            return enablePlan;
        QVariantMap details;
        details.insert("pluginId", pluginId);
        details.insert("backupDir", m_config.backupDir);
        return ActionResult::failure(QStringLiteral("no_backup_available"),
                                     QStringLiteral("plugin '%1' is not installed and has no backup archive in %2")
                                         .arg(pluginId, m_config.backupDir),
                                     ExitUsage, details, state.warnings);
    }

    QStringList warnings = state.warnings;
    ActionResult lastError;
    for (const QString &archive : candidates) {
        ActionOptions opt;
        opt.dryRun = true;
        ActionResult plan = backupRestore(archive, true, opt);
        if (plan.ok) {
            warnings << plan.warnings;
            plan.warnings = warnings;
            return plan;
        }
        lastError = plan;
        if (plan.error.code == QLatin1String("target_exists")
            || plan.error.code == QLatin1String("archive_not_found"))
            continue;
    }
    if (!lastError.error.code.isEmpty())
        return lastError;
    if (triedEnable)
        return enablePlan;
    return ActionResult::failure(QStringLiteral("no_backup_available"),
                                 QStringLiteral("no usable backup archive found for plugin '%1'").arg(pluginId),
                                 ExitUsage, {{"pluginId", pluginId}, {"backupDir", m_config.backupDir}},
                                 warnings);
}

} // namespace opm
