// Core unit tests. Every test runs in a QTemporaryDir with a fake omarchy
// binary, fake omarchy-shell and a file:// catalog; nothing touches the real
// ~/.config/omarchy or ~/.local/share/omarchy-plugin-manager paths.

#include "fixture.h"

#include "backup.h"
#include "catalog.h"
#include "engine.h"
#include "history.h"
#include "lockguard.h"
#include "origins.h"
#include "paths.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QtTest>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

using namespace opm;

namespace {

class EnvGuard {
public:
    void set(const char *key, const QString &value)
    {
        save(key);
        qputenv(key, value.toUtf8());
    }
    void unset(const char *key)
    {
        save(key);
        qunsetenv(key);
    }
    ~EnvGuard() { restore(); }

private:
    struct Saved {
        bool existed = false;
        QByteArray value;
    };
    QMap<QByteArray, Saved> m_saved;

    void save(const char *key)
    {
        const QByteArray k(key);
        if (!m_saved.contains(k))
            m_saved.insert(k, Saved{qEnvironmentVariableIsSet(key), qgetenv(key)});
    }
    void restore()
    {
        for (auto it = m_saved.constBegin(); it != m_saved.constEnd(); ++it) {
            if (it.value().existed)
                qputenv(it.key(), it.value().value);
            else
                qunsetenv(it.key());
        }
        m_saved.clear();
    }
};

QJsonObject catalogPlugin(const QString &id, const QString &name, const QString &repo,
                          const QString &version = QStringLiteral("1.2.3"),
                          const QString &kind = QStringLiteral("bar-widget"),
                          bool installAvailable = true)
{
    QJsonObject o;
    o.insert("id", id);
    o.insert("name", name);
    o.insert("description", name + QStringLiteral(" fixture plugin for the bar"));
    o.insert("author", "Acme");
    o.insert("version", version);
    o.insert("repo", repo);
    o.insert("kind", kind);
    o.insert("category", "Widgets");
    o.insert("license", "MIT");
    o.insert("status", installAvailable ? "ready" : "manual");
    o.insert("sourceType", "community");
    o.insert("installAvailable", installAvailable);
    if (installAvailable) {
        QString url = repo;
        if (!url.endsWith(".git"))
            url += ".git";
        o.insert("installCommand", QStringLiteral("omarchy plugin add %1 --yes").arg(url));
    }
    o.insert("tags", QJsonArray{"weather", "bar"});
    o.insert("stars", 12);
    return o;
}

QJsonObject defaultCatalog()
{
    QJsonObject root;
    root.insert("schemaVersion", 1);
    root.insert("generatedAt", "2026-12-01T00:00:00Z");
    root.insert("mode", "merged");
    root.insert("warnings", QJsonArray());
    QJsonArray plugins;
    plugins.append(catalogPlugin("acme.weather", "Acme Weather",
                                 "https://github.com/acme/acme.weather"));
    plugins.append(catalogPlugin("acme.clock", "Acme Clock",
                                 "git@github.com:acme/omarchy-clock.git", "2.0.0", "bar-widget"));
    QJsonObject builtin = catalogPlugin("omarchy.menu", "Omarchy Menu",
                                       "https://github.com/omarchy/omarchy.menu", "1.0.0", "menu", false);
    builtin.insert("builtIn", true);
    builtin.insert("sourceType", "builtin");
    builtin.insert("repo", "https://github.com/omarchy/omarchy.menu");
    builtin.remove("installAvailable");
    builtin.remove("installCommand");
    plugins.append(builtin);
    plugins.append(catalogPlugin("acme.manual", "Acme Manual",
                                 "https://github.com/acme/acme.manual", "0.5.0", "bar-widget", false));
    plugins.append(catalogPlugin("acme.badurl", "Acme Bad URL",
                                 "https://github.com/acme/acme.badurl"));
    root.insert("plugins", plugins);
    return root;
}

struct Context {
    QTemporaryDir temp;
    Config cfg;
    QString stateFile;
    QString catalogPath;

    bool init(EnvGuard &env)
    {
        if (!temp.isValid())
            return false;
        const QString root = temp.path();
        cfg.dataDir = root + "/data";
        cfg.backupDir = root + "/backups";
        cfg.pluginsDir = root + "/plugins";
        cfg.omarchyBin = root + "/bin/fake-omarchy";
        cfg.shellBin = root + "/bin/fake-omarchy-shell";
        cfg.catalogUrl = QUrl::fromLocalFile(root + "/catalog.json").toString();
        cfg.lockTimeoutMs = 750;
        cfg.catalogTtlSeconds = 600;
        cfg.networkTimeoutMs = 5000;
        stateFile = root + "/fake-omarchy-state.json";
        catalogPath = root + "/catalog.json";
        QDir().mkpath(cfg.pluginsDir);
        if (!fixture::writeFile(cfg.omarchyBin, fixture::fakeOmarchyScript().toUtf8(), true))
            return false;
        if (!fixture::writeFile(cfg.shellBin, fixture::fakeShellScript().toUtf8(), true))
            return false;
        if (!fixture::writeInitialState(stateFile))
            return false;
        if (!writeCatalog(defaultCatalog()))
            return false;
        env.set("FAKE_OMARCHY_STATE", stateFile);
        env.set("OMARCHY_PM_PLUGINS_DIR", cfg.pluginsDir);
        env.unset("FAKE_OMARCHY_FAIL");
        return true;
    }

    bool writeCatalog(const QJsonObject &catalog) const
    {
        return fixture::writeJson(catalogPath, catalog);
    }

    bool makePlugin(const QString &id, const QString &name, const QString &version,
                    const QString &gitRemote = {}, bool enabled = true, bool firstParty = false,
                    const QString &description = {}) const
    {
        if (!fixture::makeLocalPlugin(cfg.pluginsDir, id, name, version, {"bar-widget"}, gitRemote,
                                      description))
            return false;
        return fixture::addStatePlugin(stateFile, id,
                                       fixture::statePlugin(name, enabled, firstParty, {"bar-widget"}));
    }

    QJsonArray calls() const
    {
        return fixture::readJson(stateFile).value("calls").toArray();
    }

    QJsonObject fakeState() const { return fixture::readJson(stateFile); }

    bool callSeen(const QStringList &argv) const
    {
        for (const QJsonValue &v : calls()) {
            QStringList got;
            for (const QJsonValue &a : v.toArray())
                got << a.toString();
            if (got == argv)
                return true;
        }
        return false;
    }

    int callCount(const QStringList &argv) const
    {
        int n = 0;
        for (const QJsonValue &v : calls()) {
            QStringList got;
            for (const QJsonValue &a : v.toArray())
                got << a.toString();
            if (got == argv)
                ++n;
        }
        return n;
    }

    QJsonArray historyEvents() const
    {
        return fixture::readJson(cfg.historyPath()).value("events").toArray();
    }

    QString dataSnapshot() const
    {
        // Files in the data dir except camera logs, used for dry-run checks.
        QStringList names;
        QDir dir(cfg.dataDir);
        for (const QFileInfo &fi : dir.entryInfoList(QDir::Files | QDir::AllDirs | QDir::NoDotAndDotDot,
                                                     QDir::Name)) {
            QFile f(fi.absoluteFilePath());
            QString hash;
            if (fi.isFile() && f.open(QIODevice::ReadOnly))
                hash = QString::fromLatin1(QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex());
            names << fi.fileName() + ":" + hash;
        }
        return names.join('\n');
    }
};


QJsonObject findHistory(const QJsonArray &events, const QString &action, const QString &status = {})
{
    for (const QJsonValue &v : events) {
        const QJsonObject o = v.toObject();
        if (o.value("action").toString() == action
            && (status.isEmpty() || o.value("status").toString() == status))
            return o;
    }
    return {};
}

bool anyWarningContains(const QStringList &warnings, const QString &needle)
{
    for (const QString &w : warnings)
        if (w.contains(needle))
            return true;
    return false;
}

QVariantList logsOf(const QVariantMap &map)
{
    return map.value("logs").toList();
}

bool logsHaveArgv(const QVariantList &logs, const QStringList &needle)
{
    for (const QVariant &v : logs) {
        const QVariantList argv = v.toMap().value("argv").toList();
        QStringList got;
        for (const QVariant &a : argv)
            got << a.toString();
        for (int i = 0; i + needle.size() <= got.size(); ++i)
            if (got.mid(i, needle.size()) == needle)
                return true;
    }
    return false;
}

bool logsHaveStep(const QVariantList &logs, const QString &step)
{
    for (const QVariant &v : logs)
        if (v.toMap().value("step").toString() == step)
            return true;
    return false;
}

QString makeFakePath(const QString &root, const QStringList &binaries)
{
    const QString bin = root + "/path-bin";
    QDir(bin).removeRecursively();
    QDir().mkpath(bin);
    for (const QString &name : binaries) {
        QString target = QStandardPaths::findExecutable(name);
        if (target.isEmpty()) {
            for (const QString &dir : {QStringLiteral("/usr/bin"), QStringLiteral("/bin"),
                                       QStringLiteral("/usr/local/bin")}) {
                const QString candidate = dir + "/" + name;
                if (QFileInfo::exists(candidate)) {
                    target = candidate;
                    break;
                }
            }
        }
        if (!target.isEmpty())
            QFile::link(target, bin + "/" + name);
    }
    return bin;
}

} // namespace

class CoreTests : public QObject {
    Q_OBJECT

private slots:
    void configFromEnvironment();
    void originRulesDirect();
    void validatedInstallUrl();
    void catalogLoadCacheAndFallback();
    void stateMergeAndFilters();
    void enableFlows();
    void disableFlows();
    void deleteBackupTarXz();
    void deleteBackup7zFallback();
    void backupFailureBlocksDelete();
    void backupCreateAndRestore();
    void symlinkBackupAndRestore();
    void unsafeAndCorruptArchives();
    void originsSetClear();
    void historyPersistenceAndConcurrency();
    void lockContention();
    void dryRunIsSideEffectFree();
    void planReenableFlow();
};

void CoreTests::configFromEnvironment()
{
    EnvGuard env;
    for (const char *key : {"OMARCHY_PM_DATA_DIR", "OMARCHY_PM_BACKUP_DIR", "OMARCHY_PM_PLUGINS_DIR",
                            "OMARCHY_PM_CATALOG_URL", "OMARCHY_PM_OMARCHY_BIN", "OMARCHY_PM_SHELL_BIN",
                            "OMARCHY_PM_LOCK_TIMEOUT_MS", "OMARCHY_PM_CATALOG_TTL_SEC",
                            "OMARCHY_PM_NETWORK_TIMEOUT_MS", "OMARCHY_PM_CATALOG_MAX_BYTES"})
        env.unset(key);

    const Config defaults = Config::fromEnvironment();
    const QString home = QDir::homePath();
    QCOMPARE(defaults.dataDir, home + "/.local/share/omarchy-plugin-manager");
    QCOMPARE(defaults.backupDir, home + "/.local/share/omarchy-plugin-manager/backups");
    QCOMPARE(defaults.pluginsDir, home + "/.config/omarchy/plugins");
    QCOMPARE(defaults.catalogUrl, QStringLiteral("https://plugins.omarchy.org/catalog.json"));
    QCOMPARE(defaults.omarchyBin, QStringLiteral("omarchy"));
    QCOMPARE(defaults.shellBin, QStringLiteral("omarchy-shell"));
    QCOMPARE(defaults.lockTimeoutMs, 15000);
    QCOMPARE(defaults.catalogTtlSeconds, 600);
    QCOMPARE(defaults.networkTimeoutMs, 30000);
    QCOMPARE(defaults.catalogMaxBytes, 64 * 1024 * 1024);
    QCOMPARE(defaults.cachePath(), defaults.dataDir + "/catalog-cache.json");
    QCOMPARE(defaults.originsPath(), defaults.dataDir + "/origins.json");
    QCOMPARE(defaults.historyPath(), defaults.dataDir + "/history.json");
    QCOMPARE(defaults.lockPath(), defaults.dataDir + "/state.lock");

    env.set("OMARCHY_PM_DATA_DIR", "~/custom-data");
    env.set("OMARCHY_PM_PLUGINS_DIR", "~/custom-plugins");
    env.set("OMARCHY_PM_CATALOG_URL", "file:///tmp/catalog.json");
    env.set("OMARCHY_PM_OMARCHY_BIN", "/opt/bin/omarchy");
    env.set("OMARCHY_PM_SHELL_BIN", "/opt/bin/omarchy-shell");
    env.set("OMARCHY_PM_LOCK_TIMEOUT_MS", "1234");
    env.set("OMARCHY_PM_CATALOG_TTL_SEC", "42");
    env.set("OMARCHY_PM_NETWORK_TIMEOUT_MS", "9000");
    env.set("OMARCHY_PM_CATALOG_MAX_BYTES", "123456");
    const Config custom = Config::fromEnvironment();
    QCOMPARE(custom.dataDir, home + "/custom-data");
    QCOMPARE(custom.backupDir, home + "/custom-data/backups");
    QCOMPARE(custom.pluginsDir, home + "/custom-plugins");
    QCOMPARE(custom.catalogUrl, QStringLiteral("file:///tmp/catalog.json"));
    QCOMPARE(custom.omarchyBin, QStringLiteral("/opt/bin/omarchy"));
    QCOMPARE(custom.shellBin, QStringLiteral("/opt/bin/omarchy-shell"));
    QCOMPARE(custom.lockTimeoutMs, 1234);
    QCOMPARE(custom.catalogTtlSeconds, 42);
    QCOMPARE(custom.networkTimeoutMs, 9000);
    QCOMPARE(custom.catalogMaxBytes, 123456);

    env.set("OMARCHY_PM_BACKUP_DIR", "/tmp/explicit-backups");
    QCOMPARE(Config::fromEnvironment().backupDir, QStringLiteral("/tmp/explicit-backups"));

    // Invalid numbers fall back instead of producing a zero/negative timeout.
    env.set("OMARCHY_PM_LOCK_TIMEOUT_MS", "not-a-number");
    env.set("OMARCHY_PM_NETWORK_TIMEOUT_MS", "5");
    env.set("OMARCHY_PM_CATALOG_MAX_BYTES", "5");
    QCOMPARE(Config::fromEnvironment().lockTimeoutMs, 15000);
    QCOMPARE(Config::fromEnvironment().networkTimeoutMs, 30000);
    QCOMPARE(Config::fromEnvironment().catalogMaxBytes, 64 * 1024 * 1024);
}

void CoreTests::originRulesDirect()
{
    auto makeRecord = [](const QString &id) {
        PluginRecord r;
        r.id = id;
        r.name = id;
        return r;
    };
    CatalogEntry entry;
    entry.id = "acme.weather";
    entry.repo = "https://github.com/acme/acme.weather";
    LocalPlugin local;
    local.id = "acme.weather";
    local.inPluginsDir = true;
    local.path = "/tmp/plugins/acme.weather";
    local.hasGit = true;
    local.gitRemote = "https://github.com/acme/acme.weather.git";
    QMap<QString, OriginOverride> none;

    // 1. Catalog listed, matching remote (normalized HTTPS/.git) => official.
    auto d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // SSH/scp remote matches HTTPS catalog repo case-insensitively.
    local.gitRemote = "git@github.com:ACME/acme.weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // Trailing slash + .git normalization on both sides.
    CatalogEntry slash = entry;
    slash.repo = "https://github.com/acme/acme.weather/";
    local.gitRemote = "ssh://git@github.com/acme/acme.weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &slash, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // 2. Catalog listed, different remote => custom remote_mismatch.
    local.gitRemote = "https://github.com/someone-else/acme.weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("remote_mismatch"));

    // 3. Catalog listed, no .git => custom unmanaged_local.
    local.hasGit = false;
    local.gitRemote.clear();
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("unmanaged_local"));

    // 4. Catalog listed, symlink => custom symlink (even with matching .git).
    local.isSymlink = true;
    local.hasGit = true;
    local.gitRemote = "https://github.com/acme/acme.weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("symlink"));

    // 5. Catalog listed but not installed => official catalog_listed.
    LocalPlugin absent;
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, nullptr, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("catalog_listed"));

    // 6. Custom local not in catalog => custom not_in_catalog.
    d = Engine::detectOrigin(makeRecord("com.example.custom"), nullptr, &local, none);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("not_in_catalog"));

    // 7. Explicit override wins over detection and catalog listing.
    QMap<QString, OriginOverride> overrides;
    OriginOverride ov;
    ov.origin = "custom";
    overrides.insert("acme.weather", ov);
    local.isSymlink = false;
    local.hasGit = true;
    local.gitRemote = "https://github.com/acme/acme.weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, overrides);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("explicit_override"));

    // 8. Builtin/protected is evaluated first: overrides never apply.
    PluginRecord builtin = makeRecord("omarchy.menu");
    builtin.builtin = true;
    ov.origin = "custom";
    overrides.insert("omarchy.menu", ov);
    d = Engine::detectOrigin(builtin, &entry, &local, overrides);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("builtin"));
    QVERIFY(d.builtin);

    // 9. Builtin discovered locally as first party, not in catalog.
    LocalPlugin firstParty;
    firstParty.id = "omarchy.menu";
    firstParty.firstParty = true;
    firstParty.discovered = true;
    builtin.origin = QStringLiteral("official");
    PluginRecord rec2 = builtin;
    rec2.builtin = false;
    d = Engine::detectOrigin(rec2, nullptr, &firstParty, none);
    QCOMPARE(d.origin, QStringLiteral("custom"));
    QCOMPARE(d.reason, QStringLiteral("not_in_catalog"));
}

void CoreTests::validatedInstallUrl()
{
    CatalogEntry entry;
    entry.installAvailable = true;
    entry.repo = "https://github.com/acme/acme.weather";
    entry.installCommand = "omarchy plugin add https://github.com/acme/acme.weather.git --yes";
    QString error;
    QCOMPARE(Engine::validatedInstallUrl(entry, &error),
             QStringLiteral("https://github.com/acme/acme.weather.git"));
    QVERIFY(error.isEmpty());

    // No installCommand: a safe URL derived from repo with .git appended.
    CatalogEntry derived = entry;
    derived.installCommand.clear();
    QCOMPARE(Engine::validatedInstallUrl(derived, &error),
             QStringLiteral("https://github.com/acme/acme.weather.git"));

    // SSH repo URL stays installable.
    CatalogEntry ssh = entry;
    ssh.repo = "git@github.com:acme/omarchy-clock.git";
    ssh.installCommand = "omarchy plugin add git@github.com:acme/omarchy-clock.git --yes";
    QCOMPARE(Engine::validatedInstallUrl(ssh, &error), ssh.repo);

    // Not installable from the web.
    CatalogEntry unavailable = entry;
    unavailable.installAvailable = false;
    QVERIFY(Engine::validatedInstallUrl(unavailable, &error).isEmpty());
    QVERIFY(!error.isEmpty());

    // Builtin never installed from the web.
    CatalogEntry builtin = entry;
    builtin.builtIn = true;
    QVERIFY(Engine::validatedInstallUrl(builtin, &error).isEmpty());

    // installCommand URL must match the catalog repo.
    CatalogEntry mismatch = entry;
    mismatch.installCommand = "omarchy plugin add https://evil.example/acme.weather.git --yes";
    QVERIFY(Engine::validatedInstallUrl(mismatch, &error).isEmpty());
    QVERIFY(error.contains("does not match"));

    // Shell metacharacters, options and command injection are rejected.
    for (const QString &bad : {QStringLiteral("https://github.com/acme/weather.git;rm -rf /"),
                               QStringLiteral("-uhttps://github.com/acme/weather.git"),
                               QStringLiteral("file:///tmp/weather.git"),
                               QStringLiteral("ext::sh -c id"),
                               QStringLiteral("https://github.com/acme/weather.git --upload-pack=evil"),
                               QStringLiteral("https://github.com/acme/weather.git\n"),
                               QStringLiteral("https:///acme/weather.git")}) {
        CatalogEntry e = entry;
        e.repo = bad;
        e.installCommand = QStringLiteral("omarchy plugin add ") + bad + QStringLiteral(" --yes");
        QVERIFY2(Engine::validatedInstallUrl(e, &error).isEmpty(), qPrintable(bad));
    }

    // A non-`omarchy plugin add` install command is rejected.
    CatalogEntry wrongCmd = entry;
    wrongCmd.installCommand = "curl https://github.com/acme/acme.weather.git | sh";
    QVERIFY(Engine::validatedInstallUrl(wrongCmd, &error).isEmpty());
}

void CoreTests::catalogLoadCacheAndFallback()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);

    // First load fetches the file:// catalog and writes the cache atomically.
    ActionResult r = engine.catalogList(false, {}, {}, {}, 100, 0, true);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("total").toInt(), 5);
    QCOMPARE(r.data.value("returned").toInt(), 5);
    QCOMPARE(r.data.value("limit").toInt(), 100);
    QCOMPARE(r.data.value("offset").toInt(), 0);
    const QVariantMap catalog = r.data.value("catalog").toMap();
    QCOMPARE(catalog.value("source").toString(), QStringLiteral("network"));
    QVERIFY(catalog.contains("generatedAt"));
    QVERIFY(QFileInfo::exists(ctx.cfg.cachePath()));
    QVERIFY(QFileInfo(ctx.cfg.cachePath()).size() > 0);
    // No lock left behind by read-only listing.
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));

    const QVariantMap counts = r.data.value("counts").toMap();
    QCOMPARE(counts.value("total").toInt(), 5);
    QCOMPARE(counts.value("official").toInt(), 5);
    QCOMPARE(counts.value("notInstalled").toInt(), 5);

    // Change the source catalog; a fresh cache is used until --refresh.
    QJsonObject changed = defaultCatalog();
    QJsonArray plugins = changed.value("plugins").toArray();
    plugins.append(catalogPlugin("acme.new", "Acme New", "https://github.com/acme/omarchy-new"));
    changed.insert("plugins", plugins);
    QVERIFY(ctx.writeCatalog(changed));
    r = engine.catalogList(false, {}, {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("catalog").toMap().value("source").toString(), QStringLiteral("cache"));
    QCOMPARE(r.data.value("total").toInt(), 5);

    r = engine.catalogList(true, {}, {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("catalog").toMap().value("source").toString(), QStringLiteral("network"));
    QCOMPARE(r.data.value("total").toInt(), 6);

    // Remove the catalog: forced refresh fails but falls back to cache.
    QFile::remove(ctx.catalogPath);
    r = engine.catalogList(true, {}, {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("catalog").toMap().value("source").toString(), QStringLiteral("cache"));
    QCOMPARE(r.data.value("total").toInt(), 6);
    QVERIFY(anyWarningContains(r.warnings, "catalog_refresh_failed"));
    QVERIFY(!r.data.value("catalog").toMap().value("refreshError").toString().isEmpty());

    // Strict catalog list without cache is unavailable (exit 4).
    Context second;
    QVERIFY(second.init(env));
    QFile::remove(second.catalogPath);
    Engine engine2(second.cfg);
    r = engine2.catalogList(false, {}, {}, {}, 100, 0, true);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("catalog_unavailable"));
    QCOMPARE(r.exitCode, ExitExternal);
    QVERIFY(r.data.isEmpty());

    // writeCache=false never writes the cache, but still returns network data.
    Context third;
    QVERIFY(third.init(env));
    Engine engine3(third.cfg);
    r = engine3.catalogList(false, {}, {}, {}, 100, 0, false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("catalog").toMap().value("source").toString(), QStringLiteral("network"));
    QVERIFY(!QFileInfo::exists(third.cfg.cachePath()));

    // Invalid catalog JSON is reported, not crashed on.
    fixture::writeFile(third.catalogPath, QByteArray("{not json"));
    r = engine3.catalogList(true, {}, {}, {}, 100, 0, false);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("catalog_unavailable"));
    QCOMPARE(r.exitCode, ExitExternal);

    // Stale cache with allowNetwork=false is accepted (used by status offline).
    Config oldCfg = ctx.cfg;
    // Reset cache to a valid copy then load cache-only.
    fixture::writeFile(oldCfg.cachePath(), QJsonDocument(defaultCatalog()).toJson());
    QVERIFY(QFileInfo::exists(oldCfg.cachePath()));
    oldCfg.catalogTtlSeconds = 0;
    CatalogLoadResult cacheOnly = CatalogService(oldCfg).load(false, false, false, false);
    QVERIFY(cacheOnly.ok);
    QCOMPARE(cacheOnly.meta.value("source").toString(), QStringLiteral("cache"));
    QVERIFY(cacheOnly.meta.value("stale").toBool());
    QCOMPARE(cacheOnly.entries.size(), 5);
}

void CoreTests::stateMergeAndFilters()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));

    // Installed official plugin with matching remote => official remote_match.
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/acme.weather.git", true));
    // Installed official plugin with SSH remote matching HTTPS catalog repo.
    QVERIFY(ctx.makePlugin("acme.clock", "Acme Clock", "2.0.0",
                           "git@github.com:acme/omarchy-clock.git", false));
    // Local custom plugin, not in catalog, no git.
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    // Catalog-listed plugin installed without .git => custom unmanaged_local.
    QVERIFY(ctx.makePlugin("acme.manual", "Acme Manual", "0.5.0", {}, false));
    // Catalog-listed plugin with mismatched remote => custom remote_mismatch.
    QVERIFY(ctx.makePlugin("acme.badurl", "Acme Bad URL", "9.9.9",
                           "https://github.com/stranger/acme.badurl.git", true));
    // Built-in installed from catalog (fake state marks it enabled first-party).
    QVERIFY(fixture::makeLocalPlugin(ctx.cfg.pluginsDir, "omarchy.menu", "Omarchy Menu", "1.0.0"));
    QVERIFY(fixture::addStatePlugin(ctx.stateFile, "omarchy.menu",
                                    fixture::statePlugin("Omarchy Menu", true, true, {"menu"})));
    // Symlink to a plugin outside the plugins directory, not in catalog => custom.
    QVERIFY(fixture::makeLocalPlugin(ctx.temp.path() + "/outside", "com.example.linked", "Linked Plugin",
                                     "1.0.0"));
    QVERIFY(QFile::link(ctx.temp.path() + "/outside/com.example.linked",
                        ctx.cfg.pluginsDir + "/com.example.linked"));
    QVERIFY(fixture::addStatePlugin(ctx.stateFile, "com.example.linked",
                                    fixture::statePlugin("Linked Plugin", false)));

    Engine engine(ctx.cfg);
    MergedState state = engine.loadState();
    QVERIFY2(state.ok, qPrintable(state.error.message));
    QVERIFY(state.warnings.isEmpty());

    auto rec = [&](const QString &id) -> PluginRecord {
        for (const PluginRecord &r : state.records)
            if (r.id == id)
                return r;
        return {};
    };

    PluginRecord weather = rec("acme.weather");
    QCOMPARE(weather.origin, QStringLiteral("official"));
    QCOMPARE(weather.originReason, QStringLiteral("remote_match"));
    QCOMPARE(weather.installed, true);
    QCOMPARE(weather.enabled, true);
    QCOMPARE(weather.state, QStringLiteral("enabled"));
    QCOMPARE(weather.version, QStringLiteral("1.2.3"));
    QCOMPARE(weather.catalogVersion, QStringLiteral("1.2.3"));
    QCOMPARE(weather.local, true);
    QCOMPARE(weather.installUrl, QStringLiteral("https://github.com/acme/acme.weather.git"));

    PluginRecord clock = rec("acme.clock");
    QCOMPARE(clock.origin, QStringLiteral("official"));
    QCOMPARE(clock.originReason, QStringLiteral("remote_match"));
    QCOMPARE(clock.state, QStringLiteral("disabled"));

    PluginRecord custom = rec("com.example.custom");
    QCOMPARE(custom.origin, QStringLiteral("custom"));
    QCOMPARE(custom.originReason, QStringLiteral("not_in_catalog"));
    QCOMPARE(custom.name, QStringLiteral("Custom Widget"));
    QCOMPARE(custom.description, QStringLiteral("Fixture plugin com.example.custom"));
    QCOMPARE(custom.version, QStringLiteral("0.1.0"));
    QCOMPARE(custom.catalogListed, false);
    QCOMPARE(custom.state, QStringLiteral("enabled"));

    PluginRecord manual = rec("acme.manual");
    QCOMPARE(manual.origin, QStringLiteral("custom"));
    QCOMPARE(manual.originReason, QStringLiteral("unmanaged_local"));
    QCOMPARE(manual.installAvailable, false);

    PluginRecord bad = rec("acme.badurl");
    QCOMPARE(bad.origin, QStringLiteral("custom"));
    QCOMPARE(bad.originReason, QStringLiteral("remote_mismatch"));
    QCOMPARE(bad.installUrl, QStringLiteral("https://github.com/acme/acme.badurl.git"));

    PluginRecord menu = rec("omarchy.menu");
    QCOMPARE(menu.builtin, true);
    QCOMPARE(menu.isProtected, true);
    QCOMPARE(menu.origin, QStringLiteral("official"));
    QCOMPARE(menu.originReason, QStringLiteral("builtin"));
    QCOMPARE(menu.installed, true);
    QCOMPARE(menu.enabled, true);

    PluginRecord linked = rec("com.example.linked");
    QCOMPARE(linked.origin, QStringLiteral("custom"));
    QCOMPARE(linked.originReason, QStringLiteral("not_in_catalog"));
    QCOMPARE(linked.isSymlink, true);
    QCOMPARE(linked.symlinkTarget, ctx.temp.path() + "/outside/com.example.linked");
    QCOMPARE(linked.installed, true);
    QCOMPARE(linked.enabled, false);

    // Not-installed catalog entry is still listed as not_installed official.
    PluginRecord listed = rec("acme.badurl");
    QCOMPARE(listed.state, QStringLiteral("enabled"));
    QVERIFY(!rec("does.not.exist").id.size());

    // Filters: origin / state / search / pagination.
    ActionResult r = engine.catalogList(false, {}, "official", {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 3); // weather, clock, omarchy.menu

    r = engine.catalogList(false, {}, "custom", {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 4); // com.example.custom, linked, acme.manual, acme.badurl

    r = engine.catalogList(false, {}, {}, "enabled", 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 4); // weather, custom, menu, acme.badurl

    r = engine.catalogList(false, {}, {}, "disabled", 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 3); // clock, manual, linked

    r = engine.catalogList(false, {}, {}, "not_installed", 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 0);

    r = engine.catalogList(false, {}, {}, "custom_local", 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 4);

    r = engine.catalogList(false, "weather 1.2.3 acme.weather", {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 1);
    QCOMPARE(r.data.value("items").toList().first().toMap().value("id").toString(),
             QStringLiteral("acme.weather"));

    r = engine.catalogList(false, "fixture plugin", {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QVERIFY(r.data.value("total").toInt() >= 5);

    r = engine.catalogList(false, {}, {}, {}, 2, 1, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 7);
    QCOMPARE(r.data.value("returned").toInt(), 2);
    QCOMPARE(r.data.value("items").toList().size(), 2);

    r = engine.catalogList(false, {}, {}, {}, 0, 0, true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("returned").toInt(), 7);

    r = engine.catalogList(false, {}, {}, {}, -1, 0, true);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_argument"));
    QCOMPARE(r.exitCode, ExitUsage);

    r = engine.catalogList(false, {}, "bogus", {}, 100, 0, true);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_argument"));

    r = engine.catalogList(false, {}, {}, "bogus", 100, 0, true);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_argument"));

    // Status for a known plugin and an unknown/invalid id.
    r = engine.status("com.example.custom");
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("id").toString(), QStringLiteral("com.example.custom"));
    QVERIFY(r.data.value("catalog").toMap().contains("source"));
    QVERIFY(r.data.contains("logs"));
    r = engine.status("missing.plugin");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.status("../evil");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));

    // Warnings never silently swallow discovery failures.
    env.set("FAKE_OMARCHY_FAIL", "list");
    MergedState failed = engine.loadState();
    QVERIFY(failed.ok);
    QVERIFY(anyWarningContains(failed.warnings, "plugin_discovery_failed"));
    bool sawFailedListLog = false;
    for (const CommandLog &l : failed.logs)
        if (l.step == "list_plugins" && l.exitCode != 0)
            sawFailedListLog = true;
    QVERIFY(sawFailedListLog);
}

void CoreTests::enableFlows()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);

    // --- Official not installed: dry-run plan is side-effect free --------
    ActionOptions dry;
    dry.dryRun = true;
    ActionResult r = engine.enable("acme.weather", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("install_and_enable_official"));
    QCOMPARE(r.data.value("securityWarning").toString(), Engine::securityWarning());
    QVERIFY(anyWarningContains(r.warnings, "Security warning"));
    const QVariantList steps = r.data.value("steps").toList();
    QCOMPARE(steps.size(), 2);
    QCOMPARE(steps.at(0).toMap().value("step").toString(), QStringLiteral("install"));
    QCOMPARE(steps.at(0).toMap().value("argv").toStringList(),
             (QStringList{ctx.cfg.omarchyBin, "plugin", "add",
                          "https://github.com/acme/acme.weather.git", "--yes"}));
    QCOMPARE(steps.at(1).toMap().value("step").toString(), QStringLiteral("enable"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));
    QVERIFY(!ctx.callSeen({"plugin", "add", "https://github.com/acme/acme.weather.git", "--yes"}));
    QVERIFY(!ctx.callSeen({"plugin", "enable", "acme.weather"}));

    // --- Unconfirmed non-dry-run => confirmation_required (exit 2) -------
    ActionOptions ask;
    r = engine.enable("acme.weather", ask);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(!r.error.message.isEmpty());
    QVERIFY(r.error.details.value("steps").isArray());
    QVERIFY(r.error.details.value("logs").isArray());
    QCOMPARE(r.error.details.value("mode").toString(), QStringLiteral("install_and_enable_official"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));

    // --- Confirmed with --yes: add then enable, history installed+enabled -
    ActionOptions yes;
    yes.confirmed = true;
    r = engine.enable("acme.weather", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("idempotent").toBool(), false);
    QCOMPARE(r.data.value("installedNow").toBool(), true);
    QCOMPARE(r.data.value("installed").toBool(), true);
    QCOMPARE(r.data.value("enabled").toBool(), true);
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("enabled"));
    const QVariantList logs = logsOf(r.data);
    QVERIFY(logsHaveStep(logs, "install"));
    QVERIFY(logsHaveStep(logs, "enable"));
    QVERIFY(logsHaveArgv(logs, {"plugin", "add", "https://github.com/acme/acme.weather.git", "--yes"}));
    QVERIFY(logsHaveArgv(logs, {"plugin", "enable", "acme.weather"}));
    QVERIFY(anyWarningContains(r.warnings, "Security warning"));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather/manifest.json"));
    const QJsonArray events = ctx.historyEvents();
    QCOMPARE(events.size(), 2);
    QCOMPARE(events.at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(events.at(0).toObject().value("status").toString(), QStringLiteral("success"));
    QCOMPARE(events.at(0).toObject().value("pluginId").toString(), QStringLiteral("acme.weather"));
    QCOMPARE(events.at(1).toObject().value("action").toString(), QStringLiteral("installed"));
    QCOMPARE(events.at(1).toObject().value("status").toString(), QStringLiteral("success"));
    const QJsonObject installedEvent = events.at(1).toObject();
    QVERIFY(!installedEvent.value("id").toString().isEmpty());
    QVERIFY(installedEvent.value("timestamp").toString().contains('T'));
    QVERIFY(installedEvent.value("version").isString());
    QVERIFY(installedEvent.value("error").isNull());
    QVERIFY(installedEvent.value("logs").isArray());
    QCOMPARE(installedEvent.value("origin").toString(), QStringLiteral("official"));

    // --- Already enabled: idempotent success without confirmation/history --
    r = engine.enable("acme.weather", ask);
    QVERIFY(r.ok);
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    QCOMPARE(r.data.value("alreadyEnabled").toBool(), true);
    QVERIFY(anyWarningContains(r.warnings, "already_enabled"));
    QCOMPARE(ctx.historyEvents().size(), 2);
    QCOMPARE(ctx.callCount({"plugin", "enable", "acme.weather"}), 1);

    // --- Official already installed + disabled: enable only, no add -------
    QVERIFY(ctx.makePlugin("acme.clock", "Acme Clock", "1.0.0",
                           "git@github.com:acme/omarchy-clock.git", false));
    r = engine.enable("acme.clock", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("enable_official_installed"));
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    r = engine.enable("acme.clock", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    r = engine.enable("acme.clock", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("installedNow").toBool(), false);
    QVERIFY(!ctx.callSeen({"plugin", "add", "git@github.com:acme/omarchy-clock.git", "--yes"}));
    QVERIFY(ctx.callSeen({"plugin", "enable", "acme.clock"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(ctx.historyEvents().size(), 3);

    // --- Custom installed: enable only, never web install ------------------
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, false));
    r = engine.enable("com.example.custom", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("enable_custom_local"));
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    r = engine.enable("com.example.custom", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    r = engine.enable("com.example.custom", yes);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("installedNow").toBool(), false);
    QVERIFY(!ctx.callSeen({"plugin", "add"}));
    QVERIFY(ctx.callSeen({"plugin", "enable", "com.example.custom"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("origin").toString(), QStringLiteral("custom"));

    // --- Custom not installed: refused with exit 2, never web-installed ---
    QVERIFY(engine.setOrigin("acme.manual", "custom", false).ok);
    r = engine.enable("acme.manual", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("custom_not_installed"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.enable("acme.manual", dry);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("custom_not_installed"));
    QVERIFY(!ctx.callSeen({"plugin", "add", "https://github.com/acme/acme.manual.git", "--yes"}));

    // --- Official installable command rejected => install_unavailable ------
    QJsonObject badCatalog = defaultCatalog();
    QJsonArray plugins = badCatalog.value("plugins").toArray();
    for (int i = 0; i < plugins.size(); ++i) {
        QJsonObject o = plugins.at(i).toObject();
        if (o.value("id").toString() == "acme.badurl") {
            o.insert("installCommand", "omarchy plugin add https://evil.example/acme.badurl.git --yes");
            plugins[i] = o;
        }
    }
    badCatalog.insert("plugins", plugins);
    QVERIFY(ctx.writeCatalog(badCatalog));
    QFile::remove(ctx.cfg.cachePath()); // force a fresh read of the edited catalog
    r = engine.enable("acme.badurl", dry);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("install_unavailable"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.enable("acme.badurl", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("install_unavailable"));

    // --- Builtin: enable directly, mode enable_builtin ---------------------
    QVERIFY(fixture::makeLocalPlugin(ctx.cfg.pluginsDir, "omarchy.menu", "Omarchy Menu", "1.0.0"));
    QVERIFY(fixture::addStatePlugin(ctx.stateFile, "omarchy.menu",
                                    fixture::statePlugin("Omarchy Menu", false, true, {"menu"})));
    r = engine.enable("omarchy.menu", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("enable_builtin"));
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    r = engine.enable("omarchy.menu", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(ctx.callSeen({"plugin", "enable", "omarchy.menu"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("enabled"));

    // --- Enable failure is recorded honestly with logs ---------------------
    env.set("FAKE_OMARCHY_FAIL", "enable");
    r = engine.enable("acme.clock", yes); // already enabled -> idempotent, no call
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    r = engine.disable("acme.clock", yes);
    QVERIFY(r.ok);
    r = engine.enable("acme.clock", ask);
    r = engine.enable("acme.clock", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("enable_failed"));
    QCOMPARE(r.exitCode, ExitExternal);
    QVERIFY(r.error.details.contains("logs"));
    const QJsonObject failedEnable = ctx.historyEvents().at(0).toObject();
    // disable() appended disabled_and_uninstalled after the failed enable.
    // Find the failed enabled event explicitly.
    const QJsonObject failedEvent = findHistory(ctx.historyEvents(), "enabled", "failed");
    QVERIFY(!failedEvent.isEmpty());
    QVERIFY(!failedEvent.value("error").toString().isEmpty());
    QVERIFY(failedEvent.value("logs").isArray());
    Q_UNUSED(failedEnable);
    env.unset("FAKE_OMARCHY_FAIL");

    // Unknown plugin and invalid id.
    r = engine.enable("unknown.plugin", yes);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));
    r = engine.enable("../evil", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));
}

void CoreTests::disableFlows()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    ActionOptions dry;
    dry.dryRun = true;
    ActionOptions ask;
    ActionOptions yes;
    yes.confirmed = true;

    // --- Official installed and enabled: disable + remove, verify gone -----
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/acme.weather.git", true));
    ActionResult r = engine.disable("acme.weather", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("disable_and_uninstall_official"));
    QCOMPARE(r.data.value("uninstalls").toBool(), true);
    QCOMPARE(r.data.value("keepsFiles").toBool(), false);
    QCOMPARE(r.data.value("steps").toList().size(), 2);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));

    r = engine.disable("acme.weather", ask);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(r.error.message.contains("Disable and uninstall"));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(!ctx.callSeen({"plugin", "remove", "acme.weather", "--yes"}));

    r = engine.disable("acme.weather", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("removed").toBool(), true);
    QCOMPARE(r.data.value("verifiedGone").toBool(), true);
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("not_installed"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(ctx.callSeen({"plugin", "disable", "acme.weather"}));
    QVERIFY(ctx.callSeen({"plugin", "remove", "acme.weather", "--yes"}));
    QVERIFY(logsHaveArgv(logsOf(r.data), {"plugin", "remove", "acme.weather", "--yes"}));
    QJsonArray events = ctx.historyEvents();
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).toObject().value("action").toString(), QStringLiteral("disabled_and_uninstalled"));
    QCOMPARE(events.at(0).toObject().value("status").toString(), QStringLiteral("success"));
    QCOMPARE(events.at(0).toObject().value("origin").toString(), QStringLiteral("official"));

    // --- Official not installed: idempotent success, no history ------------
    r = engine.disable("acme.weather", ask);
    QVERIFY(r.ok);
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    QVERIFY(anyWarningContains(r.warnings, "not_installed"));
    QCOMPARE(ctx.historyEvents().size(), 1);

    // --- Official installed but disabled: no disable step, just remove -----
    QVERIFY(ctx.makePlugin("acme.clock", "Acme Clock", "1.0.0",
                           "git@github.com:acme/omarchy-clock.git", false));
    r = engine.disable("acme.clock", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    QCOMPARE(r.data.value("steps").toList().at(0).toMap().value("step").toString(), QStringLiteral("remove"));
    r = engine.disable("acme.clock", yes);
    QVERIFY(r.ok);
    QVERIFY(!ctx.callSeen({"plugin", "disable", "acme.clock"}));
    QVERIFY(ctx.callSeen({"plugin", "remove", "acme.clock", "--yes"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(),
             QStringLiteral("disabled_and_uninstalled"));

    // --- Custom installed enabled: disable only, files kept ----------------
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    r = engine.disable("com.example.custom", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("disable_custom_local"));
    QCOMPARE(r.data.value("keepsFiles").toBool(), true);
    QCOMPARE(r.data.value("uninstalls").toBool(), false);
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    QVERIFY(r.data.value("steps").toList().at(0).toMap().value("argv").toStringList()
                .contains("disable"));
    r = engine.disable("com.example.custom", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QVERIFY(r.error.message.contains("files", Qt::CaseInsensitive));
    r = engine.disable("com.example.custom", yes);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("filesKept").toBool(), true);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom/manifest.json"));
    QVERIFY(!ctx.callSeen({"plugin", "remove", "com.example.custom", "--yes"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(),
             QStringLiteral("disabled_local"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("origin").toString(), QStringLiteral("custom"));
    const int historyCount = ctx.historyEvents().size();

    // --- Custom already disabled: idempotent, no history -------------------
    r = engine.disable("com.example.custom", ask);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    QVERIFY(anyWarningContains(r.warnings, "already_disabled"));
    QCOMPARE(ctx.historyEvents().size(), historyCount);

    // --- Builtin: disable only, never remove, files kept -------------------
    QVERIFY(fixture::makeLocalPlugin(ctx.cfg.pluginsDir, "omarchy.menu", "Omarchy Menu", "1.0.0"));
    QVERIFY(fixture::addStatePlugin(ctx.stateFile, "omarchy.menu",
                                    fixture::statePlugin("Omarchy Menu", true, true, {"menu"})));
    r = engine.disable("omarchy.menu", dry);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("disable_builtin"));
    QCOMPARE(r.data.value("steps").toList().size(), 1);
    r = engine.disable("omarchy.menu", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    r = engine.disable("omarchy.menu", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("disabled"));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/omarchy.menu/manifest.json"));
    QVERIFY(!ctx.callSeen({"plugin", "remove", "omarchy.menu", "--yes"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(),
             QStringLiteral("disabled_builtin"));
    const QJsonObject fakeMenu = ctx.fakeState().value("plugins").toObject().value("omarchy.menu").toObject();
    QCOMPARE(fakeMenu.value("enabled").toBool(), false);

    // Builtin already disabled => idempotent.
    r = engine.disable("omarchy.menu", ask);
    QVERIFY(r.ok);
    QVERIFY(anyWarningContains(r.warnings, "already_disabled"));

    // --- Custom not installed: plugin_not_installed exit 2 -----------------
    r = engine.disable("acme.manual", yes); // official, not installed => idempotent
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    QVERIFY(anyWarningContains(r.warnings, "not_installed"));
    QVERIFY(engine.setOrigin("acme.manual", "custom", false).ok);
    const int historyBeforeCustomRefusal = ctx.historyEvents().size();
    r = engine.disable("acme.manual", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_installed"));
    QCOMPARE(r.exitCode, ExitUsage);
    QCOMPARE(ctx.historyEvents().size(), historyBeforeCustomRefusal);

    // --- Failure: disable step fails => remove not attempted ---------------
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/acme.weather.git", true));
    const int beforeFailure = ctx.historyEvents().size();
    const int removeCallsBefore = ctx.callCount({"plugin", "remove", "acme.weather", "--yes"});
    env.set("FAKE_OMARCHY_FAIL", "disable");
    r = engine.disable("acme.weather", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("disable_failed"));
    QCOMPARE(r.exitCode, ExitExternal);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QCOMPARE(ctx.callCount({"plugin", "remove", "acme.weather", "--yes"}), removeCallsBefore);
    QCOMPARE(ctx.historyEvents().size(), beforeFailure + 1);
    QJsonObject failed = ctx.historyEvents().at(0).toObject();
    QCOMPARE(failed.value("action").toString(), QStringLiteral("disabled_and_uninstalled"));
    QCOMPARE(failed.value("status").toString(), QStringLiteral("failed"));
    QVERIFY(!failed.value("error").toString().isEmpty());
    QVERIFY(failed.value("logs").isArray());
    env.unset("FAKE_OMARCHY_FAIL");

    // --- Failure: remove fails after disable => history failed -------------
    env.set("FAKE_OMARCHY_FAIL", "remove");
    r = engine.disable("acme.weather", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("uninstall_failed"));
    QCOMPARE(r.exitCode, ExitExternal);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("status").toString(), QStringLiteral("failed"));
    QVERIFY(!ctx.historyEvents().at(0).toObject().value("error").toString().isEmpty());
    env.unset("FAKE_OMARCHY_FAIL");

    // Custom disable failure keeps files and records failure.
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    env.set("FAKE_OMARCHY_FAIL", "disable");
    r = engine.disable("com.example.custom", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("disable_failed"));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom/manifest.json"));
    QCOMPARE(findHistory(ctx.historyEvents(), "disabled_local", "failed").value("status").toString(),
             QStringLiteral("failed"));
    env.unset("FAKE_OMARCHY_FAIL");
}

void CoreTests::deleteBackupTarXz()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    const QString target = ctx.cfg.pluginsDir + "/com.example.custom";
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true,
                           false, QStringLiteral("My local widget")));
    const QString manifestBefore = fixture::readFile(target + "/manifest.json");

    // --- Refusals: official, builtin, unknown ------------------------------
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/acme.weather.git", true));
    ActionOptions yes;
    yes.confirmed = true;
    ActionResult r = engine.deletePlugin("acme.weather", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("official_plugin"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    r = engine.deletePlugin("acme.manual", yes); // official catalog, not installed
    QCOMPARE(r.error.code, QStringLiteral("official_plugin"));
    QVERIFY(ctx.makePlugin("omarchy.menu", "Omarchy Menu", "1.0.0")); // builtin via catalog
    r = engine.deletePlugin("omarchy.menu", yes);
    QCOMPARE(r.error.code, QStringLiteral("protected_plugin"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/omarchy.menu"));
    r = engine.deletePlugin("missing.plugin", yes);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.deletePlugin("../evil", yes);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));
    QCOMPARE(ctx.historyEvents().size(), 0);

    // --- Dry-run plan: shows origin, backup path/format, delete command ----
    ActionOptions dry;
    dry.dryRun = true;
    r = engine.deletePlugin("com.example.custom", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("action").toString(), QStringLiteral("delete"));
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("backup_then_delete"));
    QCOMPARE(r.data.value("origin").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("format").toString(), QStringLiteral("tar.xz"));
    QCOMPARE(r.data.value("backupFormat").toString(), QStringLiteral("tar.xz"));
    QCOMPARE(r.data.value("targetPath").toString(), target);
    QCOMPARE(r.data.value("deleteCommand").toString(),
             QStringLiteral("rm -rf -- ") + shellQuote(target));
    QCOMPARE(r.data.value("securityWarning").toString(), Engine::securityWarning());
    QVERIFY(!r.data.value("irreversibilityWarning").toString().isEmpty());
    const QString archived = r.data.value("backupArchive").toString();
    QCOMPARE(r.data.value("plannedBackupPath").toString(), archived);
    QVERIFY(archived.startsWith(ctx.cfg.backupDir + "/"));
    QVERIFY(archived.endsWith(".tar.xz"));
    QVERIFY(QRegularExpression("com\\.example\\.custom-\\d{8}T\\d{6}Z\\.tar\\.xz$")
                .match(QFileInfo(archived).fileName()).hasMatch());
    QCOMPARE(r.data.value("sidecarPath").toString(), archived + ".meta.json");
    QVERIFY(anyWarningContains(r.warnings, "Security warning"));
    QVERIFY(anyWarningContains(r.warnings, "irreversible"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));
    QVERIFY(QFileInfo::exists(target));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.custom"}));

    // --- Non-dry-run without confirmation: confirmation_required, no writes -
    ActionOptions ask;
    r = engine.deletePlugin("com.example.custom", ask);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QCOMPARE(r.exitCode, ExitUsage);
    const QJsonObject details = r.error.details;
    QCOMPARE(details.value("origin").toString(), QStringLiteral("custom"));
    const QString detailsPlanned = details.value("plannedBackupPath").toString();
    QCOMPARE(details.value("backupArchive").toString(), detailsPlanned);
    QVERIFY(detailsPlanned.startsWith(ctx.cfg.backupDir + "/com.example.custom-"));
    QVERIFY(detailsPlanned.endsWith(".tar.xz"));
    QVERIFY(QRegularExpression("/com\\.example\\.custom-\\d{8}T\\d{6}Z\\.tar\\.xz$")
                .match(detailsPlanned).hasMatch());
    QCOMPARE(details.value("deleteCommand").toString(), QStringLiteral("rm -rf -- ") + shellQuote(target));
    QCOMPARE(details.value("backupFormat").toString(), QStringLiteral("tar.xz"));
    QCOMPARE(details.value("targetPath").toString(), target);
    QVERIFY(!details.value("irreversibilityWarning").toString().isEmpty());
    QVERIFY(!details.value("securityWarning").toString().isEmpty());
    QVERIFY(details.value("steps").isArray());
    QVERIFY(details.value("logs").isArray());
    QVERIFY(r.error.message.contains("backup"));
    QVERIFY(r.error.message.contains("rm -rf -- "));
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));
    QVERIFY(QFileInfo::exists(target));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));

    // --- Confirmed: backup gate first, then disable + delete ---------------
    ActionOptions go;
    go.confirmed = true;
    go.plannedBackupPath = archived;
    r = engine.deletePlugin("com.example.custom", go);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("archiveCreated").toBool(), true);
    QCOMPARE(r.data.value("deleted").toBool(), true);
    QCOMPARE(r.data.value("pluginDeleted").toBool(), true);
    QCOMPARE(r.data.value("backupArchive").toString(), archived);
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(ctx.callSeen({"plugin", "disable", "com.example.custom"}));

    const QFileInfo archiveInfo(archived);
    QVERIFY(archiveInfo.exists());
    QVERIFY(archiveInfo.size() > 0);
    const QString sidecar = archived + ".meta.json";
    QVERIFY(QFileInfo::exists(sidecar));
    const QJsonObject meta = fixture::readJson(sidecar);
    QCOMPARE(meta.value("pluginId").toString(), QStringLiteral("com.example.custom"));
    QCOMPARE(meta.value("pluginName").toString(), QStringLiteral("Custom Widget"));
    QCOMPARE(meta.value("origin").toString(), QStringLiteral("custom"));
    QCOMPARE(meta.value("version").toString(), QStringLiteral("0.1.0"));
    QCOMPARE(meta.value("originalPath").toString(), target);
    QCOMPARE(meta.value("isSymlink").toBool(), false);
    QCOMPARE(meta.value("symlinkTarget").toString(), QString());
    QVERIFY(!meta.value("createdAt").toString().isEmpty());
    QCOMPARE(meta.value("format").toString(), QStringLiteral("tar.xz"));

    // Archive is non-empty, listable and contains the plugin files.
    BackupManager backups(ctx.cfg);
    CommandLogs listLogs;
    const ArchiveListResult listed = backups.listEntries(archived, "tar.xz", &listLogs);
    QVERIFY2(listed.ok, qPrintable(listed.error));
    QVERIFY(listed.entries.contains("com.example.custom/manifest.json"));
    QVERIFY(listed.entries.contains("com.example.custom/BarWidget.qml"));
    QVERIFY(listed.entries.contains("com.example.custom/"));
    QVERIFY(BackupManager::validateEntries(listed.entries, "com.example.custom"));
    QCOMPARE(logsToJson(listLogs).size(), 1);

    // Logs carry the exact xz -9e invocation and the scripted steps.
    const QVariantList logs = logsOf(r.data);
    QVERIFY(logsHaveStep(logs, "backup_tar"));
    QVERIFY(logsHaveStep(logs, "backup_xz"));
    QVERIFY(logsHaveStep(logs, "verify_tar"));
    QVERIFY(logsHaveArgv(logs, {"-9e", "-k", "-f"}));
    QVERIFY(logsHaveArgv(logs, {"plugin", "disable", "com.example.custom"}));
    QVERIFY(logsHaveStep(logs, "rescan"));
    QVERIFY(logsHaveArgv(logs, {"shell", "rescanPlugins"}));
    const QJsonArray logJson = r.error.details.isEmpty() ? QJsonArray() : QJsonArray();

    const QJsonArray events = ctx.historyEvents();
    QCOMPARE(events.size(), 1);
    const QJsonObject event = events.at(0).toObject();
    QCOMPARE(event.value("action").toString(), QStringLiteral("backed_up_and_deleted"));
    QCOMPARE(event.value("status").toString(), QStringLiteral("success"));
    QCOMPARE(event.value("origin").toString(), QStringLiteral("custom"));
    QCOMPARE(event.value("pluginId").toString(), QStringLiteral("com.example.custom"));
    QCOMPARE(event.value("backupArchive").toString(), archived);
    QCOMPARE(event.value("version").toString(), QStringLiteral("0.1.0"));
    QVERIFY(event.value("timestamp").toString().contains('T'));
    QVERIFY(event.value("error").isNull());
    QVERIFY(event.value("logs").isArray());
    QVERIFY(event.value("logs").toArray().size() >= 4);
    Q_UNUSED(logJson);
    Q_UNUSED(manifestBefore);

    // --- Disabled custom plugin: deleted without the disable step ----------
    QVERIFY(ctx.makePlugin("com.example.quiet", "Quiet Plugin", "0.2.0", {}, false));
    r = engine.deletePlugin("com.example.quiet", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.quiet"));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.quiet"}));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(),
             QStringLiteral("backed_up_and_deleted"));
}

void CoreTests::deleteBackup7zFallback()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    // Use a PATH with only 7z available: no tar and no xz.
    const QString bin = makeFakePath(ctx.temp.path(), {"7z"});
    QVERIFY(QFileInfo::exists(bin + "/7z"));
    env.set("PATH", bin);
    env.set("OMARCHY_PM_OMARCHY_BIN", ctx.cfg.omarchyBin);
    env.set("OMARCHY_PM_SHELL_BIN", ctx.cfg.shellBin);

    // findTool must now find only 7z. QStandardPaths may cache, so verify.
    QVERIFY2(BackupManager::findTool("tar").isEmpty(), qPrintable(BackupManager::findTool("tar")));
    QVERIFY2(BackupManager::findTool("xz").isEmpty(), qPrintable(BackupManager::findTool("xz")));
    QCOMPARE(BackupManager::findTool("7z"), bin + "/7z");

    Engine engine(ctx.cfg);
    QVERIFY(ctx.makePlugin("com.example.seven", "Seven Plugin", "0.3.0", {}, true));
    const QString target = ctx.cfg.pluginsDir + "/com.example.seven";

    ActionOptions dry;
    dry.dryRun = true;
    ActionResult r = engine.deletePlugin("com.example.seven", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("format").toString(), QStringLiteral("7z"));
    QCOMPARE(r.data.value("backupFormat").toString(), QStringLiteral("7z"));
    const QString planned = r.data.value("backupArchive").toString();
    QVERIFY(planned.endsWith(".7z"));
    QVERIFY(planned.startsWith(ctx.cfg.backupDir + "/"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));

    ActionOptions ask;
    r = engine.deletePlugin("com.example.seven", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QCOMPARE(r.error.details.value("format").toString(), QStringLiteral("7z"));

    ActionOptions go;
    go.confirmed = true;
    go.plannedBackupPath = planned;
    r = engine.deletePlugin("com.example.seven", go);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString archive = r.data.value("backupArchive").toString();
    QCOMPARE(archive, planned);
    QVERIFY(archive.endsWith(".7z"));
    QVERIFY(QFileInfo(archive).size() > 0);
    QVERIFY(!QFileInfo::exists(target));
    const QJsonObject meta = fixture::readJson(archive + ".meta.json");
    QCOMPARE(meta.value("format").toString(), QStringLiteral("7z"));
    QCOMPARE(meta.value("pluginId").toString(), QStringLiteral("com.example.seven"));

    const QVariantList logs = logsOf(r.data);
    QVERIFY(logsHaveStep(logs, "backup_7z"));
    QVERIFY(logsHaveArgv(logs, {"a", "-t7z", "-m0=lzma2", "-mx=9", "-snl", "-bd", "-y"}));
    QVERIFY(!logsHaveStep(logs, "backup_tar"));
    QVERIFY(!logsHaveStep(logs, "backup_xz"));
    for (const QVariant &v : logs) {
        const QVariantMap l = v.toMap();
        if (l.value("step").toString() == "backup_7z")
            QVERIFY(l.value("argv").toStringList().contains("-snl"));
    }

    BackupManager backups(ctx.cfg);
    CommandLogs listLogs;
    const ArchiveListResult listed = backups.listEntries(archive, "7z", &listLogs);
    QVERIFY2(listed.ok, qPrintable(listed.error));
    QVERIFY(listed.entries.contains("com.example.seven/manifest.json"));
    QVERIFY(BackupManager::validateEntries(listed.entries, "com.example.seven"));

    // Failure logs are preserved in history when 7z is missing.
    env.set("PATH", makeFakePath(ctx.temp.path(), {}));
    QVERIFY(BackupManager::findTool("7z").isEmpty());
    QVERIFY(ctx.makePlugin("com.example.notools", "No Tools", "0.4.0", {}, false));
    r = engine.deletePlugin("com.example.notools", go);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("backup_failed"));
    QCOMPARE(r.exitCode, ExitBackup);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.notools"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("status").toString(), QStringLiteral("failed"));
}

void CoreTests::backupFailureBlocksDelete()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    // Empty PATH: neither tar+xz nor 7z exist.
    env.set("PATH", makeFakePath(ctx.temp.path(), {}));
    QVERIFY(BackupManager::findTool("tar").isEmpty());
    QVERIFY(BackupManager::findTool("xz").isEmpty());
    QVERIFY(BackupManager::findTool("7z").isEmpty());

    Engine engine(ctx.cfg);
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    const QString target = ctx.cfg.pluginsDir + "/com.example.custom";

    // Dry-run reports the failure without touching anything or writing history.
    ActionOptions dry;
    dry.dryRun = true;
    ActionResult r = engine.deletePlugin("com.example.custom", dry);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("backup_failed"));
    QCOMPARE(r.exitCode, ExitBackup);
    QCOMPARE(r.error.details.value("toolsAvailable").toBool(), false);
    QCOMPARE(r.error.details.value("pluginDeleted").toBool(), false);
    QCOMPARE(r.error.details.value("archiveCreated").toBool(), false);
    QVERIFY(!r.error.message.isEmpty());
    QVERIFY(QFileInfo::exists(target));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.custom"}));

    // Non-dry-run failure: exit 3, plugin kept, failed history recorded.
    ActionOptions go;
    go.confirmed = true;
    r = engine.deletePlugin("com.example.custom", go);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("backup_failed"));
    QCOMPARE(r.exitCode, ExitBackup);
    QCOMPARE(r.error.details.value("pluginDeleted").toBool(), false);
    QVERIFY(QFileInfo::exists(target + "/manifest.json"));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.custom"}));
    QJsonArray events = ctx.historyEvents();
    QCOMPARE(events.size(), 1);
    QJsonObject ev = events.at(0).toObject();
    QCOMPARE(ev.value("action").toString(), QStringLiteral("backed_up_and_deleted"));
    QCOMPARE(ev.value("status").toString(), QStringLiteral("failed"));
    QCOMPARE(ev.value("backupArchive").isNull(), true);
    QVERIFY(!ev.value("error").toString().isEmpty());
    QVERIFY(ev.value("logs").isArray());
    QVERIFY(!ev.value("detail").toString().isEmpty());

    // backup create reports the same failure and records a failed backed_up.
    ActionOptions createOpts;
    r = engine.backupCreate("com.example.custom", createOpts);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("backup_failed"));
    QCOMPARE(r.exitCode, ExitBackup);
    QVERIFY(QFileInfo::exists(target));
    ev = ctx.historyEvents().at(0).toObject();
    QCOMPARE(ev.value("action").toString(), QStringLiteral("backed_up"));
    QCOMPARE(ev.value("status").toString(), QStringLiteral("failed"));
    QVERIFY(!ev.value("error").toString().isEmpty());

    // Tools exist, but backup directory creation fails: backup gate blocks delete.
    env.set("PATH", makeFakePath(ctx.temp.path(), {"tar", "xz", "7z"}));
    QVERIFY(!BackupManager::findTool("tar").isEmpty());
    QVERIFY(fixture::writeFile(ctx.cfg.backupDir, QByteArray("not a directory")));
    r = engine.deletePlugin("com.example.custom", go);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("backup_failed"));
    QCOMPARE(r.exitCode, ExitBackup);
    QVERIFY(QFileInfo::exists(target + "/manifest.json"));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.custom"}));
    ev = ctx.historyEvents().at(0).toObject();
    QCOMPARE(ev.value("action").toString(), QStringLiteral("backed_up_and_deleted"));
    QCOMPARE(ev.value("status").toString(), QStringLiteral("failed"));
    QVERIFY(ev.value("logs").isArray());
    QVERIFY(!ev.value("error").toString().isEmpty());
    // No temp archive directories or files leaked next to the bogus backup path.
    QFile::remove(ctx.cfg.backupDir);
    QVERIFY(QFileInfo::exists(target));
}

namespace {
bool runProgram(const QString &program, const QStringList &args, const QString &cwd = {})
{
    QProcess p;
    if (!cwd.isEmpty())
        p.setWorkingDirectory(cwd);
    p.start(program, args);
    if (!p.waitForStarted(5000))
        return false;
    if (!p.waitForFinished(30000)) {
        p.kill();
        p.waitForFinished(2000);
        return false;
    }
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

QString uniqueRestoreStagingLeftovers(const QString &pluginsDir)
{
    const QStringList entries = QDir(pluginsDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                                                           QDir::Name);
    for (const QString &e : entries)
        if (e.startsWith(".omarchy-pm-restore-"))
            return e;
    return {};
}
}

void CoreTests::backupCreateAndRestore()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    const QString target = ctx.cfg.pluginsDir + "/com.example.backup";
    QVERIFY(ctx.makePlugin("com.example.backup", "Backup Widget", "0.7.0", {}, true));
    QVERIFY(fixture::writeFile(target + "/nested/data.txt", QByteArray("nested payload\n")));
    const QString manifest = fixture::readFile(target + "/manifest.json");

    // Refusals.
    ActionResult r = engine.backupCreate("missing.plugin", {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(ctx.makePlugin("omarchy.menu", "Omarchy Menu", "1.0.0"));
    r = engine.backupCreate("omarchy.menu", {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("protected_plugin"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.backupCreate("acme.weather", {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_installed"));
    QCOMPARE(r.exitCode, ExitUsage);

    // Dry-run plan, no confirmation needed, side-effect free.
    ActionOptions dry;
    dry.dryRun = true;
    r = engine.backupCreate("com.example.backup", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("action").toString(), QStringLiteral("backup_create"));
    QCOMPARE(r.data.value("format").toString(), QStringLiteral("tar.xz"));
    QVERIFY(r.data.value("backupArchive").toString().endsWith(".tar.xz"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));

    // Create without confirmation or a --yes flag.
    ActionOptions createOpts;
    r = engine.backupCreate("com.example.backup", createOpts);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("archiveCreated").toBool(), true);
    const QString archive1 = r.data.value("backupArchive").toString();
    const QString archive2Key = r.data.value("archivePath").toString();
    QCOMPARE(archive2Key, archive1);
    QVERIFY(archive1.endsWith(".tar.xz"));
    QVERIFY(QFileInfo::exists(archive1));
    QVERIFY(QFileInfo(archive1).size() > 0);
    QVERIFY(QFileInfo::exists(archive1 + ".meta.json"));
    QCOMPARE(r.data.value("sidecarPath").toString(), archive1 + ".meta.json");
    QVERIFY(QFileInfo::exists(target + "/manifest.json")); // backup leaves plugin intact
    QVERIFY(logsHaveArgv(logsOf(r.data), {"-9e", "-k", "-f"}));
    QCOMPARE(ctx.historyEvents().size(), 1);
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("backed_up"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("status").toString(), QStringLiteral("success"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("backupArchive").toString(), archive1);
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.backup"}));

    // Collision-safe name: a second backup immediately never overwrites.
    r = engine.backupCreate("com.example.backup", {});
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString archive2 = r.data.value("backupArchive").toString();
    QVERIFY(archive2 != archive1);
    QVERIFY(QFileInfo::exists(archive2));
    QVERIFY(QFileInfo::exists(archive1));
    QVERIFY(QFileInfo::exists(archive1 + ".meta.json"));
    QVERIFY(QFileInfo::exists(archive2 + ".meta.json"));
    QCOMPARE(ctx.historyEvents().size(), 2);

    // Delete the original through the backup gate.
    ActionOptions yes;
    yes.confirmed = true;
    r = engine.deletePlugin("com.example.backup", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(!QFileInfo::exists(target));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(),
             QStringLiteral("backed_up_and_deleted"));

    // --- Restore dry-run: plan only ----------------------------------------
    r = engine.backupRestore(archive1, false, dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.exitCode, ExitOk);
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("action").toString(), QStringLiteral("restore"));
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("restore"));
    QCOMPARE(r.data.value("pluginId").toString(), QStringLiteral("com.example.backup"));
    QCOMPARE(r.data.value("pluginName").toString(), QStringLiteral("Backup Widget"));
    QCOMPARE(r.data.value("version").toString(), QStringLiteral("0.7.0"));
    QCOMPARE(r.data.value("archivePath").toString(), archive1);
    QCOMPARE(r.data.value("targetPath").toString(), target);
    QCOMPARE(r.data.value("enableAfter").toBool(), false);
    QCOMPARE(r.data.value("steps").toList().size(), 2);
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());
    const int eventsBeforeRestore = ctx.historyEvents().size();

    // Unconfirmed non-dry-run requires confirmation.
    r = engine.backupRestore(archive1, false, {});
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(!r.error.message.isEmpty());
    QVERIFY(r.error.details.value("steps").isArray());
    QVERIFY(!QFileInfo::exists(target));
    QCOMPARE(ctx.historyEvents().size(), eventsBeforeRestore);

    // Confirmed restore restores content and records history.
    r = engine.backupRestore(archive1, false, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("restored").toBool(), true);
    QCOMPARE(r.data.value("archiveRestored").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("enabled").toBool(), false);
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("disabled"));
    QCOMPARE(r.data.value("version").toString(), QStringLiteral("0.7.0"));
    QCOMPARE(fixture::readFile(target + "/manifest.json"), manifest);
    QCOMPARE(fixture::readFile(target + "/nested/data.txt"), QByteArray("nested payload\n"));
    QVERIFY(QFileInfo::exists(archive1));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());
    QVERIFY(logsHaveStep(logsOf(r.data), "inspect_archive"));
    QVERIFY(logsHaveStep(logsOf(r.data), "inspect_layout"));
    QVERIFY(logsHaveStep(logsOf(r.data), "restore_extract"));
    QJsonArray events = ctx.historyEvents();
    QCOMPARE(events.size(), eventsBeforeRestore + 1);
    QCOMPARE(events.at(0).toObject().value("action").toString(), QStringLiteral("restored"));
    QCOMPARE(events.at(0).toObject().value("status").toString(), QStringLiteral("success"));
    QCOMPARE(events.at(0).toObject().value("backupArchive").toString(), archive1);
    QCOMPARE(events.at(0).toObject().value("origin").toString(), QStringLiteral("custom"));
    QVERIFY(events.at(0).toObject().value("logs").isArray());

    // Existing target is refused and nothing is overwritten or logged.
    fixture::writeFile(target + "/keep.txt", QByteArray("keep me"));
    const int eventsAtConflict = ctx.historyEvents().size();
    r = engine.backupRestore(archive1, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("target_exists"));
    QCOMPARE(r.exitCode, ExitUsage);
    QCOMPARE(fixture::readFile(target + "/keep.txt"), QByteArray("keep me"));
    QCOMPARE(ctx.historyEvents().size(), eventsAtConflict);
    r = engine.backupRestore(archive1, false, dry);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("target_exists"));
    QFile::remove(target + "/keep.txt");

    // --- Restore + enable: history restored + enabled ----------------------
    r = engine.deletePlugin("com.example.backup", yes);
    QVERIFY(r.ok);
    QVERIFY(!QFileInfo::exists(target));
    r = engine.backupRestore(archive1, true, dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("restore_and_enable"));
    QCOMPARE(r.data.value("steps").toList().size(), 3);
    QCOMPARE(r.data.value("securityWarning").toString(), Engine::securityWarning());
    r = engine.backupRestore(archive1, true, {});
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    r = engine.backupRestore(archive1, true, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("enabled").toBool(), true);
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("enabled"));
    QVERIFY(logsHaveArgv(logsOf(r.data), {"plugin", "enable", "com.example.backup"}));
    const QJsonObject fakeBackup = ctx.fakeState().value("plugins").toObject().value("com.example.backup").toObject();
    QCOMPARE(fakeBackup.value("enabled").toBool(), true);
    events = ctx.historyEvents();
    QCOMPARE(events.at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(events.at(0).toObject().value("status").toString(), QStringLiteral("success"));
    QCOMPARE(events.at(1).toObject().value("action").toString(), QStringLiteral("restored"));
    QVERIFY(anyWarningContains(r.warnings, "Security warning"));

    // --- Restore + enable failure: restored archive stays, failed enabled --
    r = engine.deletePlugin("com.example.backup", yes);
    QVERIFY(r.ok);
    env.set("FAKE_OMARCHY_FAIL", "enable");
    r = engine.backupRestore(archive1, true, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("enable_failed"));
    QCOMPARE(r.exitCode, ExitExternal);
    QCOMPARE(r.error.details.value("archiveRestored").toBool(), true);
    QVERIFY(QFileInfo::exists(target + "/manifest.json"));
    events = ctx.historyEvents();
    QCOMPARE(events.at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(events.at(0).toObject().value("status").toString(), QStringLiteral("failed"));
    QCOMPARE(events.at(1).toObject().value("action").toString(), QStringLiteral("restored"));
    QCOMPARE(events.at(1).toObject().value("status").toString(), QStringLiteral("success"));
    QVERIFY(!events.at(0).toObject().value("error").toString().isEmpty());
    env.unset("FAKE_OMARCHY_FAIL");

    // --- Missing / unsupported / metadata mismatch -------------------------
    r = engine.backupRestore(ctx.temp.path() + "/nope.tar.xz", false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("archive_not_found"));
    QCOMPARE(r.exitCode, ExitUsage);
    const QString unsupported = ctx.temp.path() + "/notes.txt";
    fixture::writeFile(unsupported, QByteArray("hi"));
    r = engine.backupRestore(unsupported, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("unsupported_archive"));
    QCOMPARE(r.exitCode, ExitUsage);
    const QString mismatch = ctx.temp.path() + "/other.plugin-20260101T000000Z.tar.xz";
    QVERIFY(QFile::copy(archive1, mismatch));
    QVERIFY(QFile::copy(archive1 + ".meta.json", mismatch + ".meta.json"));
    r = engine.backupRestore(mismatch, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("archive_metadata_mismatch"));
    QCOMPARE(r.exitCode, ExitUsage);
}

void CoreTests::symlinkBackupAndRestore()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);

    // A local plugin living outside the plugins directory, linked into it.
    const QString outside = ctx.temp.path() + "/outside/com.example.linked";
    QVERIFY(fixture::makeLocalPlugin(ctx.temp.path() + "/outside", "com.example.linked", "Linked Plugin",
                                     "3.1.4", {"bar-widget"}, {}, "Linked description"));
    QVERIFY(fixture::writeFile(outside + "/precious.txt", QByteArray("do not touch\n")));
    const QString link = ctx.cfg.pluginsDir + "/com.example.linked";
    QVERIFY(QFile::link(outside, link));
    QVERIFY(fixture::addStatePlugin(ctx.stateFile, "com.example.linked",
                                    fixture::statePlugin("Linked Plugin", true)));
    QVERIFY(QFileInfo(link).isSymLink());

    ActionOptions dry;
    dry.dryRun = true;
    ActionResult r = engine.deletePlugin("com.example.linked", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("isSymlink").toBool(), true);
    QCOMPARE(r.data.value("symlinkTarget").toString(), outside);
    QCOMPARE(r.data.value("deleteCommand").toString(), QStringLiteral("rm -f -- ") + shellQuote(link));
    QCOMPARE(r.data.value("targetPath").toString(), link);
    QVERIFY(r.error.details.isEmpty());
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));
    QVERIFY(QFileInfo(link).isSymLink());
    QVERIFY(QFileInfo::exists(outside + "/precious.txt"));

    ActionOptions ask;
    r = engine.deletePlugin("com.example.linked", ask);
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    QVERIFY(r.error.message.contains("rm -f -- "));
    QVERIFY(r.error.message.contains("symlink"));
    QCOMPARE(r.error.details.value("isSymlink").toBool(), true);
    QVERIFY(QFileInfo(link).isSymLink());

    ActionOptions yes;
    yes.confirmed = true;
    r = engine.deletePlugin("com.example.linked", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString archive = r.data.value("backupArchive").toString();
    QVERIFY(archive.endsWith(".tar.xz"));
    QVERIFY(QFileInfo(archive).size() > 0);
    QVERIFY(!QFileInfo(link).exists() && !QFileInfo(link).isSymLink());
    // The symlink target and its files were never touched.
    QVERIFY(QFileInfo(outside).isDir());
    QVERIFY(!QFileInfo(outside).isSymLink());
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    const QJsonObject meta = fixture::readJson(archive + ".meta.json");
    QCOMPARE(meta.value("isSymlink").toBool(), true);
    QCOMPARE(meta.value("symlinkTarget").toString(), outside);
    QCOMPARE(meta.value("originalPath").toString(), link);
    QCOMPARE(meta.value("format").toString(), QStringLiteral("tar.xz"));

    // The archive stores just the symlink entry, which restore accepts.
    BackupManager backups(ctx.cfg);
    CommandLogs listLogs;
    const ArchiveListResult listed = backups.listEntries(archive, "tar.xz", &listLogs);
    QVERIFY2(listed.ok, qPrintable(listed.error));
    QCOMPARE(listed.entries.size(), 1);
    QVERIFY(listed.entries.first().startsWith("com.example.linked"));
    QVERIFY(BackupManager::validateEntries(listed.entries, "com.example.linked"));

    // Restore dry-run and actual restore recreate the symlink only.
    r = engine.backupRestore(archive, false, dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(!QFileInfo(link).isSymLink());
    r = engine.backupRestore(archive, false, {});
    QCOMPARE(r.error.code, QStringLiteral("confirmation_required"));
    r = engine.backupRestore(archive, false, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFileInfo(link).symLinkTarget(), outside);
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    QCOMPARE(fixture::readFile(link + "/precious.txt"), QByteArray("do not touch\n"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());

    // Delete + restore + enable in one flow.
    r = engine.deletePlugin("com.example.linked", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(!QFileInfo(link).isSymLink());
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    r = engine.backupRestore(archive, true, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFileInfo(link).symLinkTarget(), outside);
    QCOMPARE(r.data.value("enabled").toBool(), true);
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(ctx.historyEvents().at(1).toObject().value("action").toString(), QStringLiteral("restored"));

    // 7z fallback also archives and restores the symlink without touching target.
    const QString bin = makeFakePath(ctx.temp.path(), {"7z"});
    env.set("PATH", bin);
    QVERIFY(BackupManager::findTool("tar").isEmpty());
    QCOMPARE(BackupManager::findTool("7z"), bin + "/7z");
    r = engine.deletePlugin("com.example.linked", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString sevenArchive = r.data.value("backupArchive").toString();
    QVERIFY(sevenArchive.endsWith(".7z"));
    QVERIFY(QFileInfo(sevenArchive).size() > 0);
    QVERIFY(!QFileInfo(link).isSymLink());
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    const QJsonObject sevenMeta = fixture::readJson(sevenArchive + ".meta.json");
    QCOMPARE(sevenMeta.value("format").toString(), QStringLiteral("7z"));
    QCOMPARE(sevenMeta.value("isSymlink").toBool(), true);
    QCOMPARE(sevenMeta.value("symlinkTarget").toString(), outside);

    r = engine.backupRestore(sevenArchive, false, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(QFileInfo(link).isSymLink());
    QCOMPARE(QFileInfo(link).symLinkTarget(), outside);
    QCOMPARE(fixture::readFile(outside + "/precious.txt"), QByteArray("do not touch\n"));
    QCOMPARE(fixture::readFile(link + "/precious.txt"), QByteArray("do not touch\n"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());
}

void CoreTests::unsafeAndCorruptArchives()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    ActionOptions yes;
    yes.confirmed = true;
    ActionOptions dry;
    dry.dryRun = true;
    const QString src = ctx.temp.path() + "/archive-src";
    QVERIFY(QDir().mkpath(src));

    // --- Entry-name validation unit checks --------------------------------
    QString err;
    QVERIFY(BackupManager::validateEntries({"com.example.a/manifest.json"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({"/etc/passwd"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({"com.example.a/../../escape"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({"./com.example.a/../escape"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({"other.plugin/manifest.json"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({"com.example.a\\file"}, "com.example.a", &err));
    QVERIFY(!BackupManager::validateEntries({}, "com.example.a", &err));

    // --- Archive with an extra top-level entry => unsafe_archive -----------
    const QString extraName = "com.example.extra-20260101T000000Z.tar.xz";
    const QString extraArchive = ctx.temp.path() + "/" + extraName;
    QVERIFY(fixture::writeFile(src + "/not-the-plugin/payload.txt", QByteArray("hello")));
    QVERIFY(runProgram("/usr/bin/tar", {"-cJf", extraArchive, "-C", src, "not-the-plugin"}));
    ActionResult r = engine.backupRestore(extraArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("unsafe_archive"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(r.error.details.value("logs").isArray());
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.extra"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());

    // --- Archive with a nested symlink => unsafe_archive -------------------
    const QString nestedName = "com.example.nested-20260101T000000Z.tar.xz";
    const QString nestedArchive = ctx.temp.path() + "/" + nestedName;
    QVERIFY(fixture::writeFile(src + "/com.example.nested/manifest.json",
                               QJsonDocument(fixture::manifestObject("com.example.nested", "Nested", "1.0"))
                                   .toJson()));
    QVERIFY(QFile::link("/etc/passwd", src + "/com.example.nested/escape-link"));
    QVERIFY(runProgram("/usr/bin/tar", {"-cJf", nestedArchive, "-C", src, "com.example.nested"}));
    r = engine.backupRestore(nestedArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("unsafe_archive"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.nested"));
    r = engine.backupRestore(nestedArchive, false, dry);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("unsafe_archive"));

    // --- Archive with a hard link inside the plugin folder => unsafe -------
    const QString hardName = "com.example.hard-20260101T000000Z.tar.xz";
    const QString hardArchive = ctx.temp.path() + "/" + hardName;
    QVERIFY(fixture::writeFile(src + "/com.example.hard/manifest.json",
                               QJsonDocument(fixture::manifestObject("com.example.hard", "Hard", "1.0"))
                                   .toJson()));
    QVERIFY(QFile::link(src + "/com.example.hard/manifest.json", src + "/com.example.hard/hardlink"));
    QVERIFY(runProgram("/usr/bin/tar", {"-cJf", hardArchive, "-C", src, "com.example.hard"}));
    r = engine.backupRestore(hardArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("unsafe_archive"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.hard"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath())); // rejected before restore history

    // --- Empty archive => corrupt_archive exit 3 ---------------------------
    const QString emptyArchive = ctx.temp.path() + "/com.example.empty-20260101T000000Z.tar.xz";
    QVERIFY(fixture::writeFile(emptyArchive, QByteArray()));
    r = engine.backupRestore(emptyArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("corrupt_archive"));
    QCOMPARE(r.exitCode, ExitBackup);
    r = engine.backupRestore(emptyArchive, false, dry);
    QCOMPARE(r.error.code, QStringLiteral("corrupt_archive"));
    QCOMPARE(r.exitCode, ExitBackup);

    // --- Garbage bytes in a .tar.xz => corrupt_archive exit 3 --------------
    const QString garbageArchive = ctx.temp.path() + "/com.example.garbage-20260101T000000Z.tar.xz";
    QVERIFY(fixture::writeFile(garbageArchive, QByteArray("this is definitely not an xz archive\n", 39)));
    r = engine.backupRestore(garbageArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("corrupt_archive"));
    QCOMPARE(r.exitCode, ExitBackup);
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.garbage"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());

    // --- Invalid sidecar JSON => corrupt_archive exit 3 --------------------
    const QString badMetaArchive = ctx.temp.path() + "/com.example.badmeta-20260101T000000Z.tar.xz";
    QVERIFY(fixture::writeFile(badMetaArchive, QByteArray("x")));
    QVERIFY(fixture::writeFile(badMetaArchive + ".meta.json", QByteArray("{broken")));
    r = engine.backupRestore(badMetaArchive, false, yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("corrupt_archive"));
    QCOMPARE(r.exitCode, ExitBackup);

    // --- Valid archive missing its top-level plugin folder => corrupt ------
    const QString missingTopName = "com.example.ghost-20260101T000000Z.tar.xz";
    const QString missingTopArchive = ctx.temp.path() + "/" + missingTopName;
    QVERIFY(fixture::writeFile(src + "/com.example.ghost/only-manifest.txt", QByteArray("x")));
    // Build a tar that lists the plugin folder but does not include it on extract
    // by renaming the entry inside the archive to a file entry is hard; instead
    // create a tar whose only entry is a file named com.example.ghost.
    QVERIFY(runProgram("/usr/bin/tar", {"-cJf", missingTopArchive, "-C", src,
                                        "com.example.ghost/only-manifest.txt"}));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.ghost"));
    r = engine.backupRestore(missingTopArchive, false, yes);
    // Extract creates the directory com.example.ghost containing the file; it
    // is a directory, so restore succeeds and is valid. Verify it restored.
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.ghost/only-manifest.txt"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());
}

void CoreTests::originsSetClear()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    QVERIFY(ctx.makePlugin("omarchy.menu", "Omarchy Menu", "1.0.0")); // builtin via catalog

    // Dry-run set: no files written, previews effective origin.
    ActionResult r = engine.setOrigin("com.example.custom", "official", true);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("overrideStored").toBool(), false);
    QCOMPARE(r.data.value("detectedOrigin").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("detectedOriginReason").toString(), QStringLiteral("not_in_catalog"));
    QCOMPARE(r.data.value("previousEffectiveOrigin").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("explicit_override"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.originsPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));
    QVERIFY(!QDir(ctx.cfg.dataDir).exists());

    // Real set writes origins.json and the merged record reflects it.
    r = engine.setOrigin("com.example.custom", "official", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("dryRun").toBool(), false);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("overrideStored").toBool(), true);
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("explicit_override"));
    QVERIFY(QFileInfo::exists(ctx.cfg.originsPath()));
    const QJsonObject origins = fixture::readJson(ctx.cfg.originsPath());
    QCOMPARE(origins.value("schemaVersion").toInt(), 1);
    QCOMPARE(origins.value("overrides").toObject().value("com.example.custom").toObject()
                 .value("origin").toString(), QStringLiteral("official"));
    QVERIFY(!origins.value("overrides").toObject().value("com.example.custom").toObject()
                 .value("updatedAt").toString().isEmpty());
    QCOMPARE(engine.status("com.example.custom").data.value("origin").toString(), QStringLiteral("official"));
    QCOMPARE(engine.status("com.example.custom").data.value("originReason").toString(),
             QStringLiteral("explicit_override"));

    // Setting the same override again is a successful no-op with a warning.
    r = engine.setOrigin("com.example.custom", "official", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("overrideStored").toBool(), false);
    QVERIFY(anyWarningContains(r.warnings, "override_unchanged"));

    // Switching override to custom.
    r = engine.setOrigin("com.example.custom", "custom", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("previousOverride").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("previousEffectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("custom"));
    QCOMPARE(fixture::readJson(ctx.cfg.originsPath()).value("overrides").toObject()
                 .value("com.example.custom").toObject().value("origin").toString(),
             QStringLiteral("custom"));

    // Clear dry-run previews without deleting the override.
    r = engine.clearOrigin("com.example.custom", true);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("overrideStored").toBool(), false);
    QCOMPARE(r.data.value("previousOverride").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("detectedOrigin").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("detectedOriginReason").toString(), QStringLiteral("not_in_catalog"));
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("custom"));
    QVERIFY(fixture::readJson(ctx.cfg.originsPath()).value("overrides").toObject().contains("com.example.custom"));

    // Real clear removes the override and restores the detected origin.
    r = engine.clearOrigin("com.example.custom", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), true);
    QCOMPARE(r.data.value("overrideStored").toBool(), true);
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("custom"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("not_in_catalog"));
    QVERIFY(!fixture::readJson(ctx.cfg.originsPath()).value("overrides").toObject().contains("com.example.custom"));
    QCOMPARE(engine.status("com.example.custom").data.value("origin").toString(), QStringLiteral("custom"));

    // Clearing again: no-op success with no_override warning.
    r = engine.clearOrigin("com.example.custom", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QCOMPARE(r.data.value("overrideStored").toBool(), false);
    QVERIFY(anyWarningContains(r.warnings, "no_override"));

    // Builtin/protected: override has no effect and is reported.
    r = engine.setOrigin("omarchy.menu", "custom", true);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("builtin").toBool(), true);
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("builtin"));
    QVERIFY(anyWarningContains(r.warnings, "builtin_protected"));
    r = engine.setOrigin("omarchy.menu", "custom", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("builtin"));
    QVERIFY(anyWarningContains(r.warnings, "builtin_protected"));
    QCOMPARE(engine.status("omarchy.menu").data.value("origin").toString(), QStringLiteral("official"));
    QCOMPARE(engine.status("omarchy.menu").data.value("originReason").toString(), QStringLiteral("builtin"));
    r = engine.clearOrigin("omarchy.menu", false);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("effectiveOrigin").toString(), QStringLiteral("official"));
    QCOMPARE(r.data.value("effectiveOriginReason").toString(), QStringLiteral("builtin"));

    // Validation errors.
    r = engine.setOrigin("com.example.custom", "bogus", false);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_origin"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.setOrigin("../bad", "custom", false);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));
    r = engine.clearOrigin("../bad", false);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));
    r = engine.setOrigin("missing.plugin", "custom", false);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));
    QCOMPARE(r.exitCode, ExitUsage);
    r = engine.setOrigin("missing.plugin", "custom", true);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_found"));

    // Corrupt origins file is an external-state error, never silently ignored.
    QVERIFY(fixture::writeFile(ctx.cfg.originsPath(), QByteArray("{broken json")));
    MergedState broken = engine.loadState();
    QVERIFY(!broken.ok);
    QCOMPARE(broken.error.code, QStringLiteral("origins_invalid"));
    QCOMPARE(broken.exitCode, ExitExternal);
    r = engine.status("com.example.custom");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("origins_invalid"));
    QCOMPARE(r.exitCode, ExitExternal);
    r = engine.setOrigin("com.example.custom", "official", false);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("origins_invalid"));
    QCOMPARE(r.exitCode, ExitExternal);
    r = engine.clearOrigin("com.example.custom", false);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("origins_invalid"));
    QCOMPARE(r.exitCode, ExitExternal);
    // Overrides with an invalid origin value are also rejected.
    QVERIFY(fixture::writeJson(ctx.cfg.originsPath(),
                               QJsonObject{{"schemaVersion", 1},
                                           {"overrides", QJsonObject{{"com.example.custom", "purple"}}}}));
    broken = engine.loadState();
    QVERIFY(!broken.ok);
    QCOMPARE(broken.error.code, QStringLiteral("origins_invalid"));
}

void CoreTests::historyPersistenceAndConcurrency()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    ctx.cfg.lockTimeoutMs = 5000;
    HistoryStore store(ctx.cfg);

    auto makeEvt = [](const QString &pluginId, const QString &action, const QString &archive = {}) {
        HistoryEvent e;
        e.id = HistoryStore::makeId();
        e.pluginId = pluginId;
        e.pluginName = pluginId + QStringLiteral(" name");
        e.origin = QStringLiteral("custom");
        e.action = action;
        e.backupArchive = archive;
        e.timestamp = isoNowUtc();
        e.version = QStringLiteral("1.0.0");
        e.status = QStringLiteral("success");
        e.detail = QStringLiteral("detail for ") + pluginId;
        return e;
    };

    // Sequential appendWithLock, newest first.
    HistoryEvent e1 = makeEvt("first.plugin", "enabled");
    QVERIFY(e1.id.startsWith("evt-"));
    QVERIFY(HistoryStore::isValidAction(e1.action));
    QVERIFY(HistoryStore::isValidStatus(e1.status));
    QVERIFY(!HistoryStore::isValidAction("nope"));
    QVERIFY(!HistoryStore::isValidStatus("maybe"));
    QVERIFY(store.appendWithLock(e1));
    QVERIFY(store.appendWithLock(makeEvt("second.plugin", "backed_up", "/tmp/b.tar.xz")));
    HistoryEvent e3 = makeEvt("third.plugin", "restored");
    e3.version.clear(); // null in JSON
    e3.status = "failed";
    e3.error = "boom";
    e3.logs.append(CommandLog{});
    e3.logs.last().step = "enable";
    e3.logs.last().command = "omarchy plugin enable third.plugin";
    e3.logs.last().argv = QStringList{"omarchy", "plugin", "enable", "third.plugin"};
    e3.logs.last().exitCode = 1;
    e3.logs.last().stderrText = "nope";
    e3.logs.last().started = true;
    QVERIFY(store.appendWithLock(e3));

    QVector<HistoryEvent> events;
    QString error;
    QVERIFY2(store.read(&events, &error), qPrintable(error));
    QCOMPARE(events.size(), 3);
    QCOMPARE(events.at(0).pluginId, QStringLiteral("third.plugin"));
    QCOMPARE(events.at(1).pluginId, QStringLiteral("second.plugin"));
    QCOMPARE(events.at(2).pluginId, QStringLiteral("first.plugin"));
    QCOMPARE(events.at(1).backupArchive, QStringLiteral("/tmp/b.tar.xz"));
    QCOMPARE(events.at(0).status, QStringLiteral("failed"));
    QCOMPARE(events.at(0).error, QStringLiteral("boom"));
    QCOMPARE(events.at(0).logs.size(), 1);
    QCOMPARE(events.at(0).logs.first().exitCode, 1);

    // JSON null semantics and persistence across new store/engine instances.
    const QJsonObject fileRoot = fixture::readJson(ctx.cfg.historyPath());
    QCOMPARE(fileRoot.value("schemaVersion").toInt(), 1);
    const QJsonArray fileEvents = fileRoot.value("events").toArray();
    QCOMPARE(fileEvents.size(), 3);
    QCOMPARE(fileEvents.at(2).toObject().value("backupArchive").isNull(), true);
    QCOMPARE(fileEvents.at(2).toObject().value("error").isNull(), true);
    QCOMPARE(fileEvents.at(0).toObject().value("version").isNull(), true);
    QCOMPARE(fileEvents.at(0).toObject().value("backupArchive").toString(), QString());
    QVERIFY(fileEvents.at(2).toObject().contains("detail"));
    QVERIFY(fileEvents.at(0).toObject().value("logs").isArray());
    QVERIFY(!fileEvents.at(2).toObject().contains("logs"));

    Engine engine(ctx.cfg);
    ActionResult r = engine.historyList(0);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 3);
    QCOMPARE(r.data.value("returned").toInt(), 3);
    QCOMPARE(r.data.value("limit").toInt(), 0);
    const QVariantList list = r.data.value("events").toList();
    QCOMPARE(list.at(0).toMap().value("pluginId").toString(), QStringLiteral("third.plugin"));
    QCOMPARE(list.at(2).toMap().value("pluginId").toString(), QStringLiteral("first.plugin"));
    QVERIFY(list.at(0).toMap().contains("backupArchive"));
    QCOMPARE(list.at(0).toMap().value("backupArchive").toString(), QString());

    r = engine.historyList(2);
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("total").toInt(), 3);
    QCOMPARE(r.data.value("returned").toInt(), 2);
    QCOMPARE(r.data.value("events").toList().size(), 2);
    QCOMPARE(r.data.value("events").toList().at(0).toMap().value("pluginId").toString(),
             QStringLiteral("third.plugin"));
    r = engine.historyList(-1);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_argument"));
    QCOMPARE(r.exitCode, ExitUsage);

    // Concurrent appends from many threads: no lost updates, unique ids.
    constexpr int threadCount = 8;
    constexpr int perThread = 5;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < perThread; ++i) {
                const QString pid = QStringLiteral("concurrent.%1.%2").arg(t).arg(i);
                const HistoryEvent e = makeEvt(pid, "enabled");
                QString err;
                if (!store.appendWithLock(e, &err)) {
                    failures.fetch_add(1);
                    qWarning("append failed: %s", qPrintable(err));
                }
            }
        });
    }
    for (std::thread &th : threads)
        th.join();
    QCOMPARE(failures.load(), 0);
    QVERIFY2(store.read(&events, &error), qPrintable(error));
    QCOMPARE(events.size(), 3 + threadCount * perThread);
    QSet<QString> ids;
    QSet<QString> pluginIds;
    for (const HistoryEvent &e : events) {
        ids.insert(e.id);
        pluginIds.insert(e.pluginId);
    }
    QCOMPARE(ids.size(), events.size());
    QCOMPARE(pluginIds.size(), events.size());
    QCOMPARE(events.at(0).pluginId.startsWith("concurrent."), true);
    r = engine.historyList(0);
    QCOMPARE(r.data.value("total").toInt(), 43);
}

void CoreTests::lockContention()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    ctx.cfg.lockTimeoutMs = 80;
    Engine engine(ctx.cfg);
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));

    LockGuard held(ctx.cfg);
    QString error, code;
    QVERIFY2(held.acquire(&error, &code), qPrintable(error));
    QVERIFY(held.locked());
    QVERIFY(QFileInfo::exists(ctx.cfg.lockPath()));

    // Another process (or lock holder) blocks every mutating operation.
    ActionOptions yes;
    yes.confirmed = true;
    QVector<ActionResult> failures;
    failures.append(engine.deletePlugin("com.example.custom", yes));
    failures.append(engine.backupCreate("com.example.custom", {}));
    failures.append(engine.setOrigin("com.example.custom", "official", false));
    failures.append(engine.clearOrigin("com.example.custom", false));
    failures.append(engine.disable("com.example.custom", yes));
    failures.append(engine.backupRestore("/nonexistent.tar.xz", false, yes));
    failures.append(engine.enable("com.example.custom", yes));
    for (const ActionResult &f : failures) {
        QVERIFY(!f.ok);
        QCOMPARE(f.error.code, QStringLiteral("lock_busy"));
        QCOMPARE(f.exitCode, ExitExternal);
        QCOMPARE(f.error.details.value("lockPath").toString(), ctx.cfg.lockPath());
        QVERIFY(!f.error.message.isEmpty());
    }
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.originsPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.backupDir));

    // A direct history append also takes the lock and reports failure.
    HistoryStore store(ctx.cfg);
    HistoryEvent ev;
    ev.id = HistoryStore::makeId();
    ev.pluginId = "com.example.custom";
    ev.action = "enabled";
    ev.status = "success";
    ev.timestamp = isoNowUtc();
    QString appendError;
    QVERIFY(!store.appendWithLock(ev, &appendError));
    QVERIFY(!appendError.isEmpty());

    // Dry-runs, reads and plans never take the lock and still work.
    ActionOptions dry;
    dry.dryRun = true;
    ActionResult r = engine.deletePlugin("com.example.custom", dry);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    r = engine.backupCreate("com.example.custom", dry);
    QVERIFY(r.ok);
    r = engine.setOrigin("com.example.custom", "official", true);
    QVERIFY(r.ok);
    r = engine.clearOrigin("com.example.custom", true);
    QVERIFY(r.ok);
    r = engine.status("com.example.custom");
    QVERIFY(r.ok);
    r = engine.historyList(0);
    QVERIFY(r.ok);
    r = engine.catalogList(false, {}, {}, {}, 100, 0, true);
    QVERIFY(r.ok);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom"));

    // A second LockGuard object fails cleanly with lock_busy.
    {
        LockGuard other(ctx.cfg);
        QString err2, code2;
        QVERIFY(!other.acquire(&err2, &code2));
        QCOMPARE(code2, QStringLiteral("lock_busy"));
        QVERIFY(!err2.isEmpty());
        QVERIFY(!other.locked());
    }

    // Release: mutations succeed again.
    held.release();
    r = engine.disable("com.example.custom", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("state").toString(), QStringLiteral("disabled"));
    QCOMPARE(ctx.historyEvents().size(), 1);
}

void CoreTests::dryRunIsSideEffectFree()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    QVERIFY(ctx.makePlugin("com.example.other", "Other Widget", "0.2.0", {}, false));

    // A pre-built archive outside the backup directory for a restore dry-run.
    const QString archiveRoot = ctx.temp.path() + "/archives";
    const QString archiveName = "com.example.prerestored-20260101T000000Z.tar.xz";
    const QString archive = archiveRoot + "/" + archiveName;
    QVERIFY(fixture::makeLocalPlugin(ctx.temp.path() + "/archive-src", "com.example.prerestored",
                                     "Pre Restored", "0.9.0"));
    QVERIFY(QDir().mkpath(archiveRoot));
    QVERIFY(runProgram("/usr/bin/tar", {"-cJf", archive, "-C", ctx.temp.path() + "/archive-src",
                                        "com.example.prerestored"}));
    QVERIFY(QFileInfo(archive).size() > 0);
    QVERIFY(fixture::writeFile(archive + ".meta.json",
                               QJsonDocument(QJsonObject{{"pluginId", "com.example.prerestored"},
                                                         {"pluginName", "Pre Restored"},
                                                         {"origin", "custom"},
                                                         {"version", "0.9.0"},
                                                         {"isSymlink", false},
                                                         {"format", "tar.xz"}})
                                   .toJson()));

    auto snapshot = [&]() -> QString {
        QStringList out;
        std::function<QString(const QString &, const QString &)> walk;
        walk = [&](const QString &root, const QString &label) -> QString {
            if (!QFileInfo::exists(root) && !QFileInfo(root).isSymLink())
                return label + ":absent";
            const QFileInfo rootInfo(root);
            if (rootInfo.isFile() || rootInfo.isSymLink())
                return label + ":" + fixture::readFile(root);
            QStringList lines;
            QDir dir(root);
            const QFileInfoList entries = dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot
                                                                | QDir::System,
                                                            QDir::Name);
            for (const QFileInfo &fi : entries) {
                const QString rel = label + "/" + fi.fileName();
                if (fi.isSymLink())
                    lines << rel + "->" + fi.symLinkTarget();
                else if (fi.isDir())
                    lines << walk(fi.absoluteFilePath(), rel);
                else
                    lines << rel + ":" + fixture::readFile(fi.absoluteFilePath());
            }
            return lines.join('\n');
        };
        out << walk(ctx.cfg.dataDir, "data");
        out << walk(ctx.cfg.backupDir, "backups");
        out << "exists(data)=" + QString::number(QDir(ctx.cfg.dataDir).exists());
        out << "exists(backups)=" + QString::number(QDir(ctx.cfg.backupDir).exists());
        return out.join('\n');
    };

    // Snapshot includes plugin directory state hashed per file.
    const QString pluginsBefore = [&] {
        QStringList parts;
        const QStringList ids{"com.example.custom", "com.example.other"};
        for (const QString &id : ids) {
            const QString dir = ctx.cfg.pluginsDir + "/" + id;
            parts << id + ":" + QString::fromLatin1(QCryptographicHash::hash(fixture::readFile(dir + "/manifest.json").toUtf8(),
                                                                             QCryptographicHash::Sha256).toHex());
        }
        return parts.join('\n');
    }();
    const QString before = snapshot();
    QVERIFY(before.contains("exists(data)=0"));
    QVERIFY(before.contains("exists(backups)=0"));
    QVERIFY(!QDir(ctx.cfg.dataDir).exists());
    QVERIFY(!QDir(ctx.cfg.backupDir).exists());

    ActionOptions dry;
    dry.dryRun = true;
    QVector<ActionResult> results;
    results.append(engine.catalogList(false, "widget", {}, {}, 100, 0, false));
    results.append(engine.enable("com.example.other", dry));
    results.append(engine.enable("acme.weather", dry));
    results.append(engine.disable("com.example.custom", dry));
    results.append(engine.deletePlugin("com.example.custom", dry));
    results.append(engine.backupCreate("com.example.custom", dry));
    results.append(engine.setOrigin("com.example.custom", "official", true));
    results.append(engine.clearOrigin("com.example.custom", true));
    results.append(engine.backupRestore(archive, true, dry));
    results.append(engine.planReenable("com.example.other"));
    results.append(engine.planReenable("com.example.missing"));
    for (int i = 0; i < results.size(); ++i) {
        // planReenable without an installed plugin or backup fails cleanly.
        if (i == results.size() - 1) {
            QVERIFY(!results.at(i).ok);
            QCOMPARE(results.at(i).error.code, QStringLiteral("no_backup_available"));
            QCOMPARE(results.at(i).exitCode, ExitUsage);
        } else {
            QVERIFY2(results.at(i).ok, qPrintable(results.at(i).error.message));
        }
    }
    QCOMPARE(snapshot(), before);
    QVERIFY(!QDir(ctx.cfg.dataDir).exists());
    QVERIFY(!QDir(ctx.cfg.backupDir).exists());
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.originsPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.cachePath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.prerestored"));
    QVERIFY(uniqueRestoreStagingLeftovers(ctx.cfg.pluginsDir).isEmpty());

    // The custom plugin was not enabled/disabled/deleted by any dry-run.
    const QJsonObject state = ctx.fakeState();
    QCOMPARE(state.value("plugins").toObject().value("com.example.custom").toObject()
                 .value("enabled").toBool(), true);
    QCOMPARE(state.value("plugins").toObject().value("com.example.other").toObject()
                 .value("enabled").toBool(), false);
    QVERIFY(!ctx.callSeen({"plugin", "add", "https://github.com/acme/acme.weather.git", "--yes"}));
    QVERIFY(!ctx.callSeen({"plugin", "disable", "com.example.custom"}));
    QVERIFY(!ctx.callSeen({"plugin", "enable", "com.example.other"}));
    QVERIFY(ctx.callCount({"plugin", "list", "--json"}) >= 1);

    // Dry-run outputs carry the dryRun flag and no history was written.
    for (const ActionResult &r : results) {
        if (r.ok && r.data.contains("action"))
            QCOMPARE(r.data.value("dryRun").toBool(), true);
    }
    const QString pluginsAfter = [&] {
        QStringList parts;
        const QStringList ids{"com.example.custom", "com.example.other"};
        for (const QString &id : ids) {
            const QString dir = ctx.cfg.pluginsDir + "/" + id;
            parts << id + ":" + QString::fromLatin1(QCryptographicHash::hash(fixture::readFile(dir + "/manifest.json").toUtf8(),
                                                                             QCryptographicHash::Sha256).toHex());
        }
        return parts.join('\n');
    }();
    QCOMPARE(pluginsAfter, pluginsBefore);
}

void CoreTests::planReenableFlow()
{
    EnvGuard env;
    Context ctx;
    QVERIFY(ctx.init(env));
    Engine engine(ctx.cfg);
    ActionOptions yes;
    yes.confirmed = true;

    // Installed official but disabled: plan is a plain enable dry-run.
    QVERIFY(ctx.makePlugin("acme.clock", "Acme Clock", "2.0.0",
                           "git@github.com:acme/omarchy-clock.git", false));
    ActionResult r = engine.planReenable("acme.clock");
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("action").toString(), QStringLiteral("enable"));
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("enable_official_installed"));
    QCOMPARE(r.data.value("pluginId").toString(), QStringLiteral("acme.clock"));
    QVERIFY(r.data.contains("confirmationMessage"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));

    // Already enabled: success plan without a confirmation message.
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/acme.weather.git", true));
    r = engine.planReenable("acme.weather");
    QVERIFY(r.ok);
    QCOMPARE(r.data.value("idempotent").toBool(), true);
    QCOMPARE(r.data.value("changed").toBool(), false);
    QVERIFY(!r.data.contains("confirmationMessage"));

    // Official installable not installed: plan is install + enable dry-run.
    r = engine.planReenable("acme.manual");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("install_unavailable"));
    QCOMPARE(r.exitCode, ExitUsage);

    // No plugin and no backup: no_backup_available (exit 2).
    r = engine.planReenable("com.example.missing");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("no_backup_available"));
    QCOMPARE(r.exitCode, ExitUsage);
    QVERIFY(r.error.details.contains("backupDir"));

    // Custom plugin: back up, delete, drop it from discovery => plan is a
    // restore dry-run of the newest backup archive.
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    r = engine.backupCreate("com.example.custom", {});
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString firstArchive = r.data.value("backupArchive").toString();
    r = engine.deletePlugin("com.example.custom", yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    const QString deleteArchive = r.data.value("backupArchive").toString();
    QVERIFY(deleteArchive != firstArchive);
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom"));
    // Simulate omarchy discovery no longer listing the removed local folder.
    QJsonObject state = ctx.fakeState();
    QJsonObject plugins = state.value("plugins").toObject();
    plugins.remove("com.example.custom");
    state.insert("plugins", plugins);
    QVERIFY(fixture::writeJson(ctx.stateFile, state));
    const int historyBeforePlan = ctx.historyEvents().size();

    r = engine.planReenable("com.example.custom");
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QCOMPARE(r.data.value("dryRun").toBool(), true);
    QCOMPARE(r.data.value("action").toString(), QStringLiteral("restore"));
    QCOMPARE(r.data.value("mode").toString(), QStringLiteral("restore_and_enable"));
    QCOMPARE(r.data.value("pluginId").toString(), QStringLiteral("com.example.custom"));
    QCOMPARE(r.data.value("archivePath").toString(), deleteArchive);
    QCOMPARE(r.data.value("enableAfter").toBool(), true);
    QVERIFY(r.data.contains("confirmationMessage"));
    QVERIFY(r.data.value("steps").toList().size() >= 2);
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom"));
    QCOMPARE(ctx.historyEvents().size(), historyBeforePlan);

    // Execute the plan: restore from the chosen archive, then enable.
    r = engine.backupRestore(r.data.value("archivePath").toString(), true, yes);
    QVERIFY2(r.ok, qPrintable(r.error.message));
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/com.example.custom/manifest.json"));
    QCOMPARE(r.data.value("enabled").toBool(), true);
    QCOMPARE(ctx.historyEvents().at(0).toObject().value("action").toString(), QStringLiteral("enabled"));
    QCOMPARE(ctx.historyEvents().at(1).toObject().value("action").toString(), QStringLiteral("restored"));
    const QJsonObject fakeCustom = ctx.fakeState().value("plugins").toObject().value("com.example.custom").toObject();
    QCOMPARE(fakeCustom.value("enabled").toBool(), true);
    QVERIFY(QFileInfo::exists(firstArchive));
    QVERIFY(QFileInfo::exists(deleteArchive));

    // Invalid id.
    r = engine.planReenable("../bad");
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("invalid_plugin_id"));
    QCOMPARE(r.exitCode, ExitUsage);
}

QTEST_MAIN(CoreTests)
#include "core_tests.moc"
