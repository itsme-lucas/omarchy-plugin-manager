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
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"

class GuiTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void loadsRealWindowWithoutWarnings();
    void filtersModelAndSwitchesViews();
    void shortcutOverlayOpens();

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

QTEST_MAIN(GuiTests)
#include "gui_tests.moc"