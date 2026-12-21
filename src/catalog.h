#pragma once

#include "paths.h"
#include "types.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace opm {

struct CatalogEntry {
    QString id;
    QString name;
    QString description;
    QString author;
    QString version;
    QString repo;
    QString kind;
    QString category;
    QString license;
    QString status;
    QString sourceType;
    QString installCommand;
    QString updatedAt;
    QString manifestPath;
    QString sourceUrl;
    QStringList tags;
    bool installAvailable = false;
    bool builtIn = false;
    int stars = 0;
};

struct CatalogLoadResult {
    bool ok = false;
    QVector<CatalogEntry> entries;
    QJsonObject meta; // generatedAt, mode, source, fetchedAt, cachePath, ...
    QStringList warnings;
    ActionError error;
    int exitCode = 0;
    QByteArray rawBytes; // raw catalog JSON as fetched from the network
};

// Loads the official catalog from network or the on-disk cache. The cache is
// the raw catalog JSON written atomically to <data dir>/catalog-cache.json;
// freshness is the cache file's mtime (10 minutes by default).
class CatalogService {
public:
    explicit CatalogService(const Config &config) : m_config(config) {}

    // forceRefresh: always try the network even if the cache is fresh.
    // allowNetwork=false: read cache only (stale allowed, never network).
    // writeCache=false: never write the cache (used by --dry-run).
    // tolerateMissing=true: a missing/unreachable catalog yields ok with no
    // entries, a warning and meta.error instead of a failure.
    CatalogLoadResult load(bool forceRefresh, bool allowNetwork, bool writeCache,
                           bool tolerateMissing) const;

    static CatalogLoadResult fetchNetwork(const Config &config);
    static bool parseCatalog(const QByteArray &bytes, QVector<CatalogEntry> *entries,
                             QJsonObject *meta, QString *error);
    bool cacheIsFresh() const;
    bool hasCache() const;

private:
    Config m_config;
};

} // namespace opm
