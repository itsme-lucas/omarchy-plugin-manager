#include "paths.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace opm {

namespace {

QString envOr(const char *name, const QString &fallback)
{
    const QString value = qEnvironmentVariable(name);
    return value.trimmed().isEmpty() ? fallback : value.trimmed();
}

int envInt(const char *name, int fallback, int minimum = 0)
{
    const QString raw = qEnvironmentVariable(name).trimmed();
    if (raw.isEmpty())
        return fallback;
    bool ok = false;
    const int value = raw.toInt(&ok);
    if (!ok || value < minimum)
        return fallback;
    return value;
}

} // namespace

QString expandHome(const QString &path)
{
    if (path == "~")
        return QDir::homePath();
    if (path.startsWith("~/"))
        return QDir::homePath() + path.mid(1);
    return path;
}

QString childPath(const QString &dir, const QString &name)
{
    QString base = dir;
    while (base.size() > 1 && base.endsWith('/'))
        base.chop(1);
    return base + "/" + name;
}

Config Config::fromEnvironment()
{
    Config c;
    const QString home = QDir::homePath();
    c.dataDir = expandHome(envOr("OMARCHY_PM_DATA_DIR", home + "/.local/share/omarchy-plugin-manager"));
    c.backupDir = expandHome(envOr("OMARCHY_PM_BACKUP_DIR", childPath(c.dataDir, "backups")));
    c.pluginsDir = expandHome(envOr("OMARCHY_PM_PLUGINS_DIR", home + "/.config/omarchy/plugins"));
    c.catalogUrl = envOr("OMARCHY_PM_CATALOG_URL", "https://plugins.omarchy.org/catalog.json");
    c.omarchyBin = envOr("OMARCHY_PM_OMARCHY_BIN", "omarchy");
    c.shellBin = envOr("OMARCHY_PM_SHELL_BIN", "omarchy-shell");
    c.lockTimeoutMs = envInt("OMARCHY_PM_LOCK_TIMEOUT_MS", 15000, 0);
    c.catalogTtlSeconds = envInt("OMARCHY_PM_CATALOG_TTL_SEC", 600, 0);
    c.networkTimeoutMs = envInt("OMARCHY_PM_NETWORK_TIMEOUT_MS", 30000, 100);
    c.catalogMaxBytes = envInt("OMARCHY_PM_CATALOG_MAX_BYTES", 64 * 1024 * 1024, 1024);
    // Normalize directories so direct-child checks compare clean absolute paths.
    c.dataDir = QDir::cleanPath(c.dataDir);
    c.backupDir = QDir::cleanPath(c.backupDir);
    c.pluginsDir = QDir::cleanPath(c.pluginsDir);
    return c;
}

QString isoTimestamp(const QDateTime &utc)
{
    return utc.toUTC().toString(Qt::ISODateWithMs);
}

QString isoNowUtc()
{
    return isoTimestamp(QDateTime::currentDateTimeUtc());
}

QString compactUtcNow()
{
    return QDateTime::currentDateTimeUtc().toString("yyyyMMdd'T'HHmmss'Z'");
}

bool isValidPluginId(const QString &id)
{
    static const QRegularExpression re("^[A-Za-z0-9][A-Za-z0-9._-]*$");
    if (id.isEmpty() || id.size() > 200)
        return false;
    if (!re.match(id).hasMatch())
        return false;
    if (id.contains(".."))
        return false;
    return true;
}

QString shellQuote(const QString &value)
{
    QString out = "'";
    for (const QChar ch : value) {
        if (ch == '\'')
            out += "'\\''";
        else
            out += ch;
    }
    out += "'";
    return out;
}

QString displayCommand(const QString &program, const QStringList &args)
{
    QStringList parts;
    const QString prog = program.contains(' ') ? shellQuote(program) : program;
    parts << prog;
    for (const QString &arg : args) {
        static const QRegularExpression safe("^[A-Za-z0-9_@%+=:,./-]+$");
        if (!arg.isEmpty() && safe.match(arg).hasMatch())
            parts << arg;
        else
            parts << shellQuote(arg);
    }
    return parts.join(' ');
}

bool isSafeGitUrl(const QString &raw)
{
    const QString url = raw.trimmed();
    if (url.isEmpty() || url != raw)
        return false;
    if (url.startsWith('-'))
        return false;
    // Reject any whitespace/control character and shell metacharacters.
    static const QRegularExpression forbidden("[\\s\\x00-\\x1f;|&$`<>()\\\\\"'*?{}]");
    if (forbidden.match(url).hasMatch())
        return false;
    static const QRegularExpression httpsRe("^https?://[A-Za-z0-9.-]+(?::[0-9]+)?/[A-Za-z0-9._~/-]+$");
    static const QRegularExpression sshRe("^(?:ssh|git)://[A-Za-z0-9._-]+(?:@[A-Za-z0-9.-]+)?(?::[0-9]+)?/[A-Za-z0-9._~/-]+$");
    static const QRegularExpression scpRe("^git@[A-Za-z0-9.-]+:[A-Za-z0-9._~/-]+$");
    return httpsRe.match(url).hasMatch() || sshRe.match(url).hasMatch() || scpRe.match(url).hasMatch();
}

QString normalizeRepoUrl(const QString &raw)
{
    QString url = raw.trimmed();
    if (url.isEmpty())
        return {};
    // scp-like: git@github.com:owner/repo.git
    static const QRegularExpression scp("^(?:[^@/]+@)?([^:/]+):(.+)$");
    const QRegularExpressionMatch scpMatch = scp.match(url);
    if (!url.contains("://") && scpMatch.hasMatch()) {
        url = "https://" + scpMatch.captured(1) + "/" + scpMatch.captured(2);
    }
    const QUrl parsed(url);
    QString host;
    QString path;
    if (parsed.isValid() && !parsed.scheme().isEmpty() && !parsed.host().isEmpty()) {
        host = parsed.host();
        path = parsed.path();
    } else {
        // Fallback: strip scheme and leading slashes.
        QString rest = url;
        const int scheme = rest.indexOf("://");
        if (scheme >= 0)
            rest = rest.mid(scheme + 3);
        const int slash = rest.indexOf('/');
        if (slash < 0) {
            host = rest;
        } else {
            host = rest.left(slash);
            path = rest.mid(slash);
        }
    }
    const int at = host.lastIndexOf('@');
    if (at >= 0)
        host = host.mid(at + 1);
    while (path.endsWith('/'))
        path.chop(1);
    if (path.endsWith(".git", Qt::CaseInsensitive))
        path.chop(4);
    while (path.startsWith('/'))
        path.remove(0, 1);
    QString result = path.isEmpty() ? host : host + "/" + path;
    return result.toLower();
}

bool isDirectChildOf(const QString &path, const QString &dir)
{
    if (path.isEmpty() || dir.isEmpty())
        return false;
    const QString cleanPath = QDir::cleanPath(path);
    const QString cleanDir = QDir::cleanPath(dir);
    const QFileInfo info(cleanPath);
    return QDir::cleanPath(info.absolutePath()) == cleanDir && !info.fileName().isEmpty()
           && info.fileName() != "." && info.fileName() != "..";
}

} // namespace opm
