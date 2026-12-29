#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>

namespace opm {

// All paths and external commands come from the environment so tests and
// automation never need the real user config or plugins directory.
struct Config {
    QString dataDir;
    QString backupDir;
    QString pluginsDir;
    QString catalogUrl;
    QString omarchyBin;
    QString shellBin;
    int lockTimeoutMs = 15000;
    int catalogTtlSeconds = 600;
    int networkTimeoutMs = 30000;
    int catalogMaxBytes = 64 * 1024 * 1024;

    static Config fromEnvironment();

    QString cachePath() const { return dataDir + "/catalog-cache.json"; }
    QString originsPath() const { return dataDir + "/origins.json"; }
    QString historyPath() const { return dataDir + "/history.json"; }
    QString lockPath() const { return dataDir + "/state.lock"; }
};

QString isoNowUtc();
QString compactUtcNow();
QString isoTimestamp(const QDateTime &utc);

// Plugin ids: ^[A-Za-z0-9][A-Za-z0-9._-]*$ and never containing "..".
bool isValidPluginId(const QString &id);

// Display-only quoting. Commands are always executed through QProcess with an
// argument list, never through a shell.
QString shellQuote(const QString &value);
QString displayCommand(const QString &program, const QStringList &args);

// Canonical form for comparing git remotes: lower-case host/owner/repo, with
// scheme, credentials, trailing slash and ".git" removed. Handles
// https://host/owner/repo(.git), git@host:owner/repo(.git) and ssh://git@host/owner/repo.
QString normalizeRepoUrl(const QString &url);

// True for URLs that are safe to hand to `omarchy plugin add` as a single argv
// entry (https/http/ssh/git or scp-like git@host:path) with no shell or option
// characters.
bool isSafeGitUrl(const QString &url);

// Expand a leading "~/" against the home directory.
QString expandHome(const QString &path);

// Joins a base directory and a direct child name with "/" (no trailing slash).
QString childPath(const QString &dir, const QString &name);

// True if path is a direct child of dir (not nested deeper).
bool isDirectChildOf(const QString &path, const QString &dir);

} // namespace opm
