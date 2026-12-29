#include "catalog.h"

#include "jsonstore.h"

#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QTimer>
#include <QUrl>

namespace opm {

namespace {

QJsonObject catalogHeaderMeta(const QJsonObject &root)
{
    QJsonObject meta;
    meta.insert("generatedAt", root.value("generatedAt").toString());
    meta.insert("stateSchemaVersion", root.value("stateSchemaVersion").toInt());
    meta.insert("mode", root.value("mode").toString());
    meta.insert("catalogWarnings", root.value("warnings").toArray());
    return meta;
}

QByteArray readLocalCatalog(const QString &catalogUrl, QString *error)
{
    QUrl url(catalogUrl);
    QString path;
    if (url.scheme() == "file")
        path = url.toLocalFile();
    else if (url.scheme().isEmpty())
        path = catalogUrl;
    else {
        if (error)
            *error = QStringLiteral("unsupported catalog URL scheme: %1").arg(url.scheme());
        return {};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot read catalog file %1: %2").arg(path, file.errorString());
        return {};
    }
    return file.readAll();
}

QByteArray fetchHttp(const Config &config, QString *error)
{
    const QUrl url(config.catalogUrl);
    if (!url.isValid() || (url.scheme() != "http" && url.scheme() != "https")) {
        if (error)
            *error = QStringLiteral("invalid catalog URL: %1").arg(config.catalogUrl);
        return {};
    }
    QNetworkAccessManager manager;
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "omarchy-pm/1.0");
    request.setTransferTimeout(config.networkTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = manager.get(request);

    const qint64 maxBytes = qMax(1, config.catalogMaxBytes);
    QByteArray bytes;
    bool exceeded = false;
    bool timedOut = false;

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        reply->abort();
        loop.quit();
    });

    auto stopForSize = [&] {
        if (exceeded)
            return;
        exceeded = true;
        bytes.clear();
        reply->abort();
        loop.quit();
    };
    QObject::connect(reply, &QNetworkReply::metaDataChanged, &loop, [&] {
        const QVariant length = reply->header(QNetworkRequest::ContentLengthHeader);
        if (length.isValid() && length.toLongLong() > maxBytes)
            stopForSize();
    });
    auto readBounded = [&] {
        if (exceeded)
            return;
        const qint64 remaining = maxBytes - bytes.size() + 1;
        const QByteArray chunk = reply->read(remaining);
        if (chunk.isEmpty())
            return;
        if (bytes.size() + chunk.size() > maxBytes) {
            stopForSize();
            return;
        }
        bytes.append(chunk);
    };
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, readBounded);
    QObject::connect(reply, &QNetworkReply::finished, &loop, [&] {
        readBounded();
        loop.quit();
    });

    timer.start(config.networkTimeoutMs);
    if (!reply->isFinished())
        loop.exec();
    timer.stop();

    QString err;
    if (exceeded) {
        err = QStringLiteral("catalog response exceeds the %1 byte limit").arg(maxBytes);
    } else if (timedOut) {
        err = QStringLiteral("timed out after %1 ms").arg(config.networkTimeoutMs);
    } else if (reply->error() != QNetworkReply::NoError) {
        err = reply->errorString();
    } else {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 200) {
            err = QStringLiteral("HTTP status %1").arg(status);
        } else if (bytes.isEmpty()) {
            err = QStringLiteral("empty response body");
        }
    }
    delete reply;
    if (!err.isEmpty()) {
        if (error)
            *error = err;
        return {};
    }
    return bytes;
}

} // namespace

bool CatalogService::parseCatalog(const QByteArray &bytes, QVector<CatalogEntry> *entries,
                                  QJsonObject *meta, QString *error)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = QStringLiteral("catalog is not valid JSON: %1").arg(parseError.errorString());
        return false;
    }
    if (!doc.isObject()) {
        if (error)
            *error = QStringLiteral("catalog root is not a JSON object");
        return false;
    }
    const QJsonObject root = doc.object();
    if (!root.value("plugins").isArray()) {
        if (error)
            *error = QStringLiteral("catalog has no plugins array");
        return false;
    }
    QVector<CatalogEntry> parsed;
    const QJsonArray plugins = root.value("plugins").toArray();
    parsed.reserve(plugins.size());
    QSet<QString> seen;
    for (const QJsonValue &value : plugins) {
        if (!value.isObject())
            continue;
        const QJsonObject obj = value.toObject();
        CatalogEntry e;
        e.id = obj.value("id").toString().trimmed();
        if (e.id.isEmpty() || seen.contains(e.id))
            continue;
        seen.insert(e.id);
        e.name = obj.value("name").toString();
        if (e.name.isEmpty())
            e.name = e.id;
        e.description = obj.value("description").toString();
        e.author = obj.value("author").toString();
        e.version = obj.value("version").toString();
        e.repo = obj.value("repo").toString();
        e.kind = obj.value("kind").toString();
        e.category = obj.value("category").toString();
        e.license = obj.value("license").toString();
        e.status = obj.value("status").toString();
        e.sourceType = obj.value("sourceType").toString();
        e.installCommand = obj.value("installCommand").toString();
        e.updatedAt = obj.value("repositoryUpdatedAt").toString();
        if (e.updatedAt.isEmpty())
            e.updatedAt = obj.value("versionUpdatedAt").toString();
        if (e.updatedAt.isEmpty())
            e.updatedAt = obj.value("updatedAt").toString();
        e.manifestPath = obj.value("manifestPath").toString();
        e.sourceUrl = obj.value("sourceUrl").toString();
        e.tags = obj.value("tags").toVariant().toStringList();
        e.installAvailable = obj.value("installAvailable").toBool();
        e.builtIn = obj.value("builtIn").toBool() || e.sourceType == "builtin";
        e.stars = obj.value("stars").toInt(0);
        parsed.append(e);
    }
    if (entries)
        *entries = parsed;
    if (meta)
        *meta = catalogHeaderMeta(root);
    return true;
}

bool CatalogService::hasCache() const
{
    return QFileInfo::exists(m_config.cachePath());
}

bool CatalogService::cacheIsFresh() const
{
    if (m_config.catalogTtlSeconds <= 0)
        return false;
    const QFileInfo info(m_config.cachePath());
    if (!info.exists() || info.size() <= 0)
        return false;
    const QDateTime modified = info.lastModified().toUTC();
    if (!modified.isValid())
        return false;
    const qint64 age = modified.secsTo(QDateTime::currentDateTimeUtc());
    return age >= 0 && age <= m_config.catalogTtlSeconds;
}

CatalogLoadResult CatalogService::fetchNetwork(const Config &config)
{
    CatalogLoadResult result;
    QString error;
    const QUrl url(config.catalogUrl);
    QByteArray bytes;
    if (url.scheme() == "file" || url.scheme().isEmpty())
        bytes = readLocalCatalog(config.catalogUrl, &error);
    else
        bytes = fetchHttp(config, &error);
    if (error.isEmpty() && bytes.isEmpty())
        error = QStringLiteral("empty catalog response");
    if (!error.isEmpty()) {
        result.ok = false;
        result.error.code = QStringLiteral("catalog_fetch_failed");
        result.error.message = error;
        result.exitCode = ExitExternal;
        return result;
    }
    QJsonObject headerMeta;
    QString parseError;
    if (!parseCatalog(bytes, &result.entries, &headerMeta, &parseError)) {
        result.ok = false;
        result.error.code = QStringLiteral("catalog_invalid");
        result.error.message = parseError;
        result.exitCode = ExitExternal;
        return result;
    }
    result.ok = true;
    result.meta = headerMeta;
    result.meta.insert("source", "network");
    result.meta.insert("fetchedAt", isoNowUtc());
    result.rawBytes = bytes;
    return result;
}

CatalogLoadResult CatalogService::load(bool forceRefresh, bool allowNetwork, bool writeCache,
                                       bool tolerateMissing) const
{
    CatalogLoadResult result;
    const QString cachePath = m_config.cachePath();
    const QFileInfo cacheInfo(cachePath);

    bool cacheValid = false;
    QVector<CatalogEntry> cacheEntries;
    QJsonObject cacheMeta;
    QByteArray cacheBytes;
    QString cacheError;
    if (cacheInfo.exists() && cacheInfo.isFile()) {
        QFile cacheFile(cachePath);
        if (cacheFile.open(QIODevice::ReadOnly)) {
            cacheBytes = cacheFile.readAll();
            cacheValid = parseCatalog(cacheBytes, &cacheEntries, &cacheMeta, &cacheError);
        } else {
            cacheError = cacheFile.errorString();
        }
    }
    const QDateTime cacheModified = cacheInfo.lastModified().toUTC();
    const bool fresh = cacheValid && cacheIsFresh();

    if (!forceRefresh && fresh) {
        result.ok = true;
        result.entries = cacheEntries;
        result.meta = cacheMeta;
        result.meta.insert("source", "cache");
        result.meta.insert("fetchedAt", isoTimestamp(cacheModified));
        result.meta.insert("cachePath", cachePath);
        return result;
    }

    if (!allowNetwork) {
        if (cacheValid) {
            result.ok = true;
            result.entries = cacheEntries;
            result.meta = cacheMeta;
            result.meta.insert("source", "cache");
            result.meta.insert("fetchedAt", isoTimestamp(cacheModified));
            result.meta.insert("cachePath", cachePath);
            if (!fresh)
                result.meta.insert("stale", true);
            return result;
        }
        // Cache is missing or unusable and the caller asked for no network.
        result.ok = true;
        result.meta.insert("source", "none");
        result.meta.insert("cachePath", cachePath);
        if (cacheInfo.exists()) {
            const QString msg = QStringLiteral("catalog cache is unusable: %1").arg(cacheError);
            result.meta.insert("error", msg);
            result.warnings << msg;
        }
        return result;
    }

    CatalogLoadResult network = fetchNetwork(m_config);
    if (network.ok) {
        QString writeError;
        if (writeCache && !writeBytesAtomic(cachePath, network.rawBytes, &writeError))
            network.warnings << QStringLiteral("catalog_cache_write_failed: %1").arg(writeError);
        result.ok = true;
        result.entries = network.entries;
        result.warnings = network.warnings;
        result.meta = network.meta;
        result.meta.insert("cachePath", cachePath);
        const QDateTime now = QDateTime::currentDateTimeUtc();
        result.meta.insert("fetchedAt", isoTimestamp(now));
        return result;
    }

    // Network/parse failure: fall back to a cache if one is usable.
    const QString reason = network.error.code + QStringLiteral(": ") + network.error.message;
    if (cacheValid) {
        result.ok = true;
        result.entries = cacheEntries;
        result.meta = cacheMeta;
        result.meta.insert("source", "cache");
        result.meta.insert("fetchedAt", isoTimestamp(cacheModified));
        result.meta.insert("cachePath", cachePath);
        result.meta.insert("refreshError", reason);
        result.warnings << QStringLiteral("catalog_refresh_failed: %1; using cached catalog from %2")
                               .arg(reason, isoTimestamp(cacheModified));
        return result;
    }
    const QString msg = QStringLiteral("catalog unavailable and no usable cache at %1: %2")
                            .arg(cachePath, reason);
    if (tolerateMissing) {
        result.ok = true;
        result.meta.insert("source", "none");
        result.meta.insert("cachePath", cachePath);
        result.meta.insert("error", msg);
        result.warnings << msg;
        return result;
    }
    result.ok = false;
    result.error.code = QStringLiteral("catalog_unavailable");
    result.error.message = msg;
    result.error.details = QJsonObject{{"url", m_config.catalogUrl}, {"cachePath", cachePath}};
    result.exitCode = ExitExternal;
    return result;
}

} // namespace opm
