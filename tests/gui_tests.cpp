// Real-window tests for the native Qt Quick app. Runs offscreen under CTest
// and fails on any QML warning. All paths are temporary; no user state is read
// or written.

#include "fixture.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "theme.h"

class GuiTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void loadsRealWindowWithoutWarnings();
    void filtersModelAndSwitchesViews();
    void shortcutOverlayOpens();
    void themeParsesAliasesAndDetectsMode();
    void themeFollowsLiveThemeSwitch();
    void themeUpdatesQmlPalette();

private:
    QTemporaryDir m_tmp;
    QString m_pluginsDir;
    QString m_dataDir;
};

void GuiTests::initTestCase()
{
    QVERIFY(m_tmp.isValid());
    m_pluginsDir = m_tmp.path() + "/plugins";
    m_dataDir = m_tmp.path() + "/data";
    QVERIFY(QDir().mkpath(m_pluginsDir));
    QVERIFY(QDir().mkpath(m_dataDir));

    const QString fake = m_tmp.path() + "/fake-omarchy";
    QVERIFY(fixture::writeFile(fake, fixture::fakeOmarchyScript().toUtf8(), true));
    const QString state = m_tmp.path() + "/fake-state.json";
    QVERIFY(fixture::writeInitialState(state));
    QVERIFY(fixture::makeLocalPlugin(m_pluginsDir, QStringLiteral("com.example.custom"),
                                     QStringLiteral("Custom Local"), QStringLiteral("1.0.0")));
    QVERIFY(fixture::addStatePlugin(
        state, QStringLiteral("com.example.custom"),
        fixture::statePlugin(QStringLiteral("Custom Local"), false)));

    // A fresh on-disk cache avoids any network dependency. The invalid URL
    // makes a background refresh fail softly while the quick/cache load wins.
    QJsonObject official;
    official.insert("id", "acme.weather");
    official.insert("name", "Acme Weather");
    official.insert("description", "A pastel weather widget.");
    official.insert("author", "Acme");
    official.insert("version", "1.2.3");
    official.insert("kind", "Bar widget");
    official.insert("category", "Widgets");
    official.insert("status", "Available");
    official.insert("repo", "https://github.com/acme/acme.weather");
    official.insert("sourceType", "community");
    official.insert("installAvailable", true);
    official.insert("installCommand", "omarchy plugin add https://github.com/acme/acme.weather.git --enable");
    QJsonArray plugins{official};
    QJsonObject catalog;
    catalog.insert("generatedAt", "2026-12-21T00:00:00.000Z");
    catalog.insert("stateSchemaVersion", 2);
    catalog.insert("mode", "production");
    catalog.insert("warnings", QJsonArray());
    catalog.insert("plugins", plugins);
    QVERIFY(fixture::writeFile(m_dataDir + "/catalog-cache.json",
                               QJsonDocument(catalog).toJson(QJsonDocument::Compact)));

    qputenv("OMARCHY_PM_DATA_DIR", m_dataDir.toUtf8());
    qputenv("OMARCHY_PM_BACKUP_DIR", (m_dataDir + "/backups").toUtf8());
    qputenv("OMARCHY_PM_PLUGINS_DIR", m_pluginsDir.toUtf8());
    qputenv("OMARCHY_PM_CATALOG_URL", "http://127.0.0.1:1/catalog.json");
    qputenv("OMARCHY_PM_NETWORK_TIMEOUT_MS", "500");
    qputenv("OMARCHY_PM_OMARCHY_BIN", fake.toUtf8());
    qputenv("OMARCHY_PM_SHELL_BIN", (m_tmp.path() + "/fake-omarchy-shell").toUtf8());
    QVERIFY(fixture::writeFile(m_tmp.path() + "/fake-omarchy-shell",
                               QByteArray("#!/bin/sh\nexit 0\n"), true));
    qputenv("FAKE_OMARCHY_STATE", state.toUtf8());
    QQuickStyle::setStyle(QStringLiteral("Basic"));
}

void GuiTests::loadsRealWindowWithoutWarnings()
{
    Backend backend;
    QQmlApplicationEngine engine;
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings += errors; });
    engine.setInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(&backend)}});
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");

    QObject *root = engine.rootObjects().constFirst();
    auto *window = qobject_cast<QQuickWindow *>(root);
    QVERIFY(window);
    QCOMPARE(window->title(), QStringLiteral("Omarchy Plugin Manager"));
    QVERIFY(root->property("backend").value<QObject *>() == &backend);

    QVERIFY(root->findChild<QObject *>(QStringLiteral("catalogTab")));
    QVERIFY(root->findChild<QObject *>(QStringLiteral("historyTab")));
    QVERIFY(root->findChild<QObject *>(QStringLiteral("searchField")));
    QVERIFY(root->findChild<QObject *>(QStringLiteral("pluginList")));
    QVERIFY(root->findChild<QObject *>(QStringLiteral("refreshButton")));

    QTest::qWait(200);
    QStringList messages;
    for (const QQmlError &error : warnings)
        messages << error.toString();
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}

void GuiTests::filtersModelAndSwitchesViews()
{
    Backend backend;
    QQmlApplicationEngine engine;
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings += errors; });
    engine.setInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(&backend)}});
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    QObject *root = engine.rootObjects().constFirst();

    backend.initialize();
    QTRY_VERIFY_WITH_TIMEOUT(backend.visibleCount() >= 2, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!backend.busy(), 15000);
    QCOMPARE(backend.pluginModel()->rowCount(), 2);

    backend.setOriginFilter(QStringLiteral("official"));
    QTRY_COMPARE(backend.visibleCount(), 1);
    backend.setOriginFilter(QStringLiteral("custom"));
    QTRY_COMPARE(backend.visibleCount(), 1);
    backend.clearFilters();
    QTRY_COMPARE(backend.visibleCount(), 2);

    backend.setSearchText(QStringLiteral("weather"));
    QTRY_COMPARE(backend.visibleCount(), 1);
    backend.setSearchText(QString());
    backend.setStateFilter(QStringLiteral("not_installed"));
    QTRY_COMPARE(backend.visibleCount(), 1);
    backend.setStateFilter(QStringLiteral("all"));

    root->setProperty("currentView", 1);
    QTRY_COMPARE(root->property("currentView").toInt(), 1);
    QVERIFY(root->findChild<QObject *>(QStringLiteral("historyList")));
    root->setProperty("currentView", 0);
    QTRY_COMPARE(root->property("currentView").toInt(), 0);

    QTest::qWait(100);
    QStringList messages;
    for (const QQmlError &error : warnings)
        messages << error.toString();
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}

void GuiTests::shortcutOverlayOpens()
{
    Backend backend;
    QQmlApplicationEngine engine;
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings += errors; });
    engine.setInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(&backend)}});
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    QObject *root = engine.rootObjects().constFirst();
    auto *overlay = root->findChild<QObject *>(QStringLiteral("shortcutsOverlay"));
    QVERIFY(overlay);
    QVERIFY(!overlay->property("visible").toBool());
    root->setProperty("helpOpen", true);
    QTRY_VERIFY(overlay->property("visible").toBool());
    root->setProperty("helpOpen", false);
    QTRY_VERIFY(!overlay->property("visible").toBool());
    QTest::qWait(100);
    QStringList messages;
    for (const QQmlError &error : warnings)
        messages << error.toString();
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}

void GuiTests::themeParsesAliasesAndDetectsMode()
{
    const QString dir = m_tmp.path() + "/alias-theme";
    QVERIFY(QDir().mkpath(dir));
    const QString path = dir + "/colors.toml";
    QVERIFY(fixture::writeFile(path,
        QByteArray("bg = \"#101010\"\nfg = \"#f0f0f0\"\naccent = \"#ffd60a\"\n"
                   "color1 = \"#ff0000\"\ncolor2 = \"#00ff00\"\nmode = \"light\"\n")));
    Theme::Palette parsed = Theme::readThemeColors(path);
    QVERIFY(parsed.light);
    QCOMPARE(parsed.colors.value("background"), QColor("#101010"));
    QCOMPARE(parsed.colors.value("foreground"), QColor("#f0f0f0"));
    QCOMPARE(parsed.colors.value("red"), QColor("#ff0000"));
    QCOMPARE(parsed.colors.value("green"), QColor("#00ff00"));

    // No mode key: a light.mode marker beside colors.toml marks a light theme.
    QVERIFY(fixture::writeFile(path, QByteArray("background = \"#202020\"\nforeground = \"#e0e0e0\"\n")));
    QVERIFY(!Theme::readThemeColors(path).light);
    QVERIFY(fixture::writeFile(dir + "/light.mode", QByteArray()));
    QVERIFY(Theme::readThemeColors(path).light);
    QVERIFY(QFile::remove(dir + "/light.mode"));

    // With neither marker, background brightness decides.
    QVERIFY(fixture::writeFile(path, QByteArray("background = \"#f4f4f4\"\nforeground = \"#222222\"\n")));
    QVERIFY(Theme::readThemeColors(path).light);

    // Missing file falls back to the built-in dark palette.
    Theme fallback(m_tmp.path() + "/does-not-exist");
    QVERIFY(!fallback.light());
    const QVariantMap p = fallback.palette();
    QCOMPARE(p.size(), 15);
    QCOMPARE(p.value("background").toString(), QStringLiteral("#0e0e10"));
    QCOMPARE(p.value("accent").toString(), QStringLiteral("#ffd60a"));
    QCOMPARE(p.value("accentForeground").toString(), QStringLiteral("#000000"));
}

void GuiTests::themeFollowsLiveThemeSwitch()
{
    const QString current = m_tmp.path() + "/omarchy-current";
    QVERIFY(QDir().mkpath(current + "/theme"));
    const QString colors = current + "/theme/colors.toml";
    const QByteArray dark("mode = \"dark\"\naccent = \"#81a1c1\"\nbackground = \"#2e3440\"\n"
                          "foreground = \"#d8dee9\"\nred = \"#bf616a\"\ngreen = \"#a3be8c\"\n"
                          "yellow = \"#ebcb8b\"\ncyan = \"#88c0d0\"\nmagenta = \"#b48ead\"\n");
    const QByteArray light("mode = \"light\"\naccent = \"#1e66f5\"\nbackground = \"#eff1f5\"\n"
                           "foreground = \"#4c4f69\"\nred = \"#d20f39\"\ngreen = \"#40a02b\"\n"
                           "yellow = \"#df8e1d\"\ncyan = \"#179299\"\nmagenta = \"#8839ef\"\n");
    QVERIFY(fixture::writeFile(colors, dark));

    Theme theme(current);
    QVERIFY(!theme.light());
    const QVariantMap darkPalette = theme.palette();
    QCOMPARE(darkPalette.value("background").toString(), QStringLiteral("#2e3440"));
    QCOMPARE(darkPalette.value("accentForeground").toString(), QStringLiteral("#000000"));
    const QString darkSurface = darkPalette.value("surface").toString();
    const QString darkBorder = darkPalette.value("border").toString();

    QSignalSpy spy(&theme, &Theme::changed);
    QVERIFY(fixture::writeFile(colors, light));
    QTRY_VERIFY_WITH_TIMEOUT(theme.light(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 3000);
    const QVariantMap lightPalette = theme.palette();
    QCOMPARE(lightPalette.value("background").toString(), QStringLiteral("#eff1f5"));
    QCOMPARE(lightPalette.value("accent").toString(), QStringLiteral("#1e66f5"));
    QCOMPARE(lightPalette.value("accentForeground").toString(), QStringLiteral("#ffffff"));
    QCOMPARE(lightPalette.value("text").toString(), QStringLiteral("#4c4f69"));
    QVERIFY(lightPalette.value("surface").toString() != darkSurface);
    QVERIFY(lightPalette.value("border").toString() != darkBorder);
    QVERIFY(lightPalette.value("textMuted").toString() != lightPalette.value("text").toString());

    // Switching back to dark updates live again.
    QVERIFY(fixture::writeFile(colors, dark));
    QTRY_VERIFY_WITH_TIMEOUT(!theme.light(), 3000);
    QTRY_COMPARE(theme.palette().value("background").toString(), QStringLiteral("#2e3440"));
}

void GuiTests::themeUpdatesQmlPalette()
{
    const QString current = m_tmp.path() + "/omarchy-qml-current";
    QVERIFY(QDir().mkpath(current + "/theme"));
    const QString colors = current + "/theme/colors.toml";
    QVERIFY(fixture::writeFile(colors,
        QByteArray("mode = \"dark\"\nbackground = \"#2e3440\"\nforeground = \"#d8dee9\"\n"
                   "accent = \"#81a1c1\"\n")));

    Theme theme(current);
    Backend backend;
    QQmlApplicationEngine engine;
    QList<QQmlError> warnings;
    connect(&engine, &QQmlApplicationEngine::warnings, this,
            [&warnings](const QList<QQmlError> &errors) { warnings += errors; });
    engine.setInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(&backend)},
                                 {QStringLiteral("appTheme"), QVariant::fromValue(&theme)}});
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    QVERIFY2(!engine.rootObjects().isEmpty(), "Main.qml failed to load");
    QObject *root = engine.rootObjects().constFirst();

    QVariantMap shown = root->property("theme").toMap();
    QCOMPARE(shown.value("background").toString(), QStringLiteral("#2e3440"));
    QVERIFY(shown.contains(QStringLiteral("surface")));
    QVERIFY(shown.contains(QStringLiteral("accentForeground")));

    QVERIFY(fixture::writeFile(colors,
        QByteArray("mode = \"light\"\nbackground = \"#eff1f5\"\nforeground = \"#4c4f69\"\n"
                   "accent = \"#1e66f5\"\n")));
    QTRY_COMPARE_WITH_TIMEOUT(root->property("theme").toMap().value("background").toString(),
                              QStringLiteral("#eff1f5"), 3000);
    QCOMPARE(root->property("theme").toMap().value("accentForeground").toString(),
             QStringLiteral("#ffffff"));
    QTest::qWait(100);
    QStringList messages;
    for (const QQmlError &error : warnings)
        messages << error.toString();
    QVERIFY2(messages.isEmpty(), qPrintable(messages.join('\n')));
}

QTEST_MAIN(GuiTests)
#include "gui_tests.moc"