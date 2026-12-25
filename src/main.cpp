// omarchy-plugin-manager — native Qt Quick desktop app for managing Omarchy plugins.

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <memory>

#include "backend.h"
#include "theme.h"

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omarchy-plugin-manager"));
    app.setApplicationDisplayName(QStringLiteral("Omarchy Plugin Manager"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setOrganizationName(QStringLiteral("Omarchy"));

    // Matches the installed .desktop file so the compositor (Wayland app_id)
    // and launcher resolve the icon. The qrc copy covers running from build/.
    app.setDesktopFileName(QStringLiteral("omarchy-plugin-manager"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("omarchy-plugin-manager"),
                                       QIcon(QStringLiteral(":/omarchy-plugin-manager.svg"))));

    // Deliberately Basic, never Material: all controls are custom flat pastel
    // rectangles with 1px borders and zero radius.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    Backend backend;
    // Live Omarchy palette: colors.toml + light/dark mode, re-read whenever
    // Omarchy switches themes.
    Theme theme;

    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("backend"), QVariant::fromValue(&backend)},
                                 {QStringLiteral("appTheme"), QVariant::fromValue(&theme)}});
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] {
        qWarning("QML object creation failed");
    });
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app, [](const QList<QQmlError> &errors) {
        for (const QQmlError &error : errors)
            qWarning("%s", qPrintable(error.toString()));
    });
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    backend.initialize();

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split(QLatin1Char('x'));
            if (size.size() == 2)
                window->resize(size[0].toInt(), size[1].toInt());
        }
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                if (engine.rootObjects().isEmpty())
                    return;
                const auto shortcuts = engine.rootObjects().constFirst()->findChildren<QObject *>();
                for (QObject *shortcut : shortcuts) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS")
                              ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS")
                              : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&app, &engine, &backend, shot] {
            auto *window = engine.rootObjects().isEmpty()
                               ? nullptr
                               : qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
            if (!window) {
                QCoreApplication::quit();
                return;
            }
            // Give the async catalog/local refresh a moment to settle, but
            // never wait for a full network timeout in a screenshot run.
            auto *settle = new QTimer(&app);
            settle->setInterval(150);
            auto waited = std::make_shared<int>(0);
            QObject::connect(settle, &QTimer::timeout, &app, [&app, &backend, window, shot, settle, waited] {
                *waited += 150;
                if (!backend.busy() || *waited >= 6000) {
                    settle->stop();
                    window->grabWindow().save(shot);
                    QCoreApplication::quit();
                }
            });
            settle->start();
        });
    }

    return app.exec();
}
