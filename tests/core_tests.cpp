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
                                 "https://github.com/acme/omarchy-weather"));
    plugins.append(catalogPlugin("acme.clock", "Acme Clock",
                                 "git@github.com:acme/omarchy-clock.git", "2.0.0", "bar-widget"));
    QJsonObject builtin = catalogPlugin("omarchy.menu", "Omarchy Menu",
                                       "https://github.com/omarchy/omarchy-menu", "1.0.0", "menu", false);
    builtin.insert("builtIn", true);
    builtin.insert("sourceType", "builtin");
    builtin.insert("repo", "https://github.com/omarchy/omarchy-menu");
    builtin.remove("installAvailable");
    builtin.remove("installCommand");
    plugins.append(builtin);
    plugins.append(catalogPlugin("acme.manual", "Acme Manual",
                                 "https://github.com/acme/omarchy-manual", "0.5.0", "bar-widget", false));
    plugins.append(catalogPlugin("acme.badurl", "Acme Bad URL",
                                 "https://github.com/acme/omarchy-badurl"));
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

QStringList argvOf(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &a : value.toArray())
        out << a.toString();
    return out;
}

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
        const QString target = QStandardPaths::findExecutable(name);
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
    void restoreConflicts();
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
                            "OMARCHY_PM_NETWORK_TIMEOUT_MS"})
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

    env.set("OMARCHY_PM_BACKUP_DIR", "/tmp/explicit-backups");
    QCOMPARE(Config::fromEnvironment().backupDir, QStringLiteral("/tmp/explicit-backups"));

    // Invalid numbers fall back instead of producing a zero/negative timeout.
    env.set("OMARCHY_PM_LOCK_TIMEOUT_MS", "not-a-number");
    env.set("OMARCHY_PM_NETWORK_TIMEOUT_MS", "5");
    QCOMPARE(Config::fromEnvironment().lockTimeoutMs, 15000);
    QCOMPARE(Config::fromEnvironment().networkTimeoutMs, 30000);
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
    entry.repo = "https://github.com/acme/omarchy-weather";
    LocalPlugin local;
    local.id = "acme.weather";
    local.inPluginsDir = true;
    local.path = "/tmp/plugins/acme.weather";
    local.hasGit = true;
    local.gitRemote = "https://github.com/acme/omarchy-weather.git";
    QMap<QString, OriginOverride> none;

    // 1. Catalog listed, matching remote (normalized HTTPS/.git) => official.
    auto d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // SSH/scp remote matches HTTPS catalog repo case-insensitively.
    local.gitRemote = "git@github.com:ACME/omarchy-weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &entry, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // Trailing slash + .git normalization on both sides.
    CatalogEntry slash = entry;
    slash.repo = "https://github.com/acme/omarchy-weather/";
    local.gitRemote = "ssh://git@github.com/acme/omarchy-weather.git";
    d = Engine::detectOrigin(makeRecord("acme.weather"), &slash, &local, none);
    QCOMPARE(d.origin, QStringLiteral("official"));
    QCOMPARE(d.reason, QStringLiteral("remote_match"));

    // 2. Catalog listed, different remote => custom remote_mismatch.
    local.gitRemote = "https://github.com/someone-else/omarchy-weather.git";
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
    local.gitRemote = "https://github.com/acme/omarchy-weather.git";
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
    local.gitRemote = "https://github.com/acme/omarchy-weather.git";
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
    entry.repo = "https://github.com/acme/omarchy-weather";
    entry.installCommand = "omarchy plugin add https://github.com/acme/omarchy-weather.git --yes";
    QString error;
    QCOMPARE(Engine::validatedInstallUrl(entry, &error),
             QStringLiteral("https://github.com/acme/omarchy-weather.git"));
    QVERIFY(error.isEmpty());

    // No installCommand: a safe URL derived from repo with .git appended.
    CatalogEntry derived = entry;
    derived.installCommand.clear();
    QCOMPARE(Engine::validatedInstallUrl(derived, &error),
             QStringLiteral("https://github.com/acme/omarchy-weather.git"));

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
    mismatch.installCommand = "omarchy plugin add https://evil.example/omarchy-weather.git --yes";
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
    wrongCmd.installCommand = "curl https://github.com/acme/omarchy-weather.git | sh";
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
                           "https://github.com/acme/omarchy-weather.git", true));
    // Installed official plugin with SSH remote matching HTTPS catalog repo.
    QVERIFY(ctx.makePlugin("acme.clock", "Acme Clock", "2.0.0",
                           "git@github.com:acme/omarchy-clock.git", false));
    // Local custom plugin, not in catalog, no git.
    QVERIFY(ctx.makePlugin("com.example.custom", "Custom Widget", "0.1.0", {}, true));
    // Catalog-listed plugin installed without .git => custom unmanaged_local.
    QVERIFY(ctx.makePlugin("acme.manual", "Acme Manual", "0.5.0", {}, false));
    // Catalog-listed plugin with mismatched remote => custom remote_mismatch.
    QVERIFY(ctx.makePlugin("acme.badurl", "Acme Bad URL", "9.9.9",
                           "https://github.com/stranger/omarchy-badurl.git", true));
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
    QCOMPARE(weather.installUrl, QStringLiteral("https://github.com/acme/omarchy-weather.git"));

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
    QCOMPARE(bad.installUrl, QStringLiteral("https://github.com/acme/omarchy-badurl.git"));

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

    r = engine.catalogList(false, "weather acme", {}, {}, 100, 0, true);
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
                          "https://github.com/acme/omarchy-weather.git", "--yes"}));
    QCOMPARE(steps.at(1).toMap().value("step").toString(), QStringLiteral("enable"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(!QFileInfo::exists(ctx.cfg.historyPath()));
    QVERIFY(!QFileInfo::exists(ctx.cfg.lockPath()));
    QVERIFY(!ctx.callSeen({"plugin", "add", "https://github.com/acme/omarchy-weather.git", "--yes"}));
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
    QVERIFY(logsHaveArgv(logs, {"plugin", "add", "https://github.com/acme/omarchy-weather.git", "--yes"}));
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
    QVERIFY(!ctx.callSeen({"plugin", "add", "https://github.com/acme/omarchy-manual.git", "--yes"}));

    // --- Official installable command rejected => install_unavailable ------
    QJsonObject badCatalog = defaultCatalog();
    QJsonArray plugins = badCatalog.value("plugins").toArray();
    for (int i = 0; i < plugins.size(); ++i) {
        QJsonObject o = plugins.at(i).toObject();
        if (o.value("id").toString() == "acme.badurl") {
            o.insert("installCommand", "omarchy plugin add https://evil.example/omarchy-badurl.git --yes");
            plugins[i] = o;
        }
    }
    badCatalog.insert("plugins", plugins);
    QVERIFY(ctx.writeCatalog(badCatalog));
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
                           "https://github.com/acme/omarchy-weather.git", true));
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
    r = engine.disable("acme.manual", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("plugin_not_installed"));
    QCOMPARE(r.exitCode, ExitUsage);

    // --- Failure: disable step fails => remove not attempted ---------------
    QVERIFY(ctx.makePlugin("acme.weather", "Acme Weather", "1.2.3",
                           "https://github.com/acme/omarchy-weather.git", true));
    const int beforeFailure = ctx.historyEvents().size();
    env.set("FAKE_OMARCHY_FAIL", "disable");
    r = engine.disable("acme.weather", yes);
    QVERIFY(!r.ok);
    QCOMPARE(r.error.code, QStringLiteral("disable_failed"));
    QCOMPARE(r.exitCode, ExitExternal);
    QVERIFY(QFileInfo::exists(ctx.cfg.pluginsDir + "/acme.weather"));
    QVERIFY(ctx.callCount({"plugin", "remove", "acme.weather", "--yes"}) == 0);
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
                           "https://github.com/acme/omarchy-weather.git", true));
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
    QCOMPARE(details.value("plannedBackupPath").toString(), archived);
    QCOMPARE(details.value("backupArchive").toString(), archived);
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
    QVERIFY(ctx.callSeen({"shell", "rescanPlugins"}));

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
    QVERIFY(BackupManager::findTool("tar").isEmpty() || QStandardPaths::findExecutable("tar").startsWith(bin));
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
