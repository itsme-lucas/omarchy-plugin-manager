#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

// Follows the active Omarchy theme live. It reads the same colors.toml that
// Omarchy writes to ~/.local/state/omarchy/current/theme/, watches for theme
// and light/dark mode changes, and exposes a complete flat UI palette derived
// from those colors (background, surfaces, borders, text, accent and soft
// status fills that stay readable in both light and dark modes).
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap palette READ palette NOTIFY changed)
    Q_PROPERTY(bool light READ light NOTIFY changed)

public:
    // Tests pass a temporary Omarchy "current" directory; the app uses the
    // default ~/.local/state/omarchy/current.
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr);

    bool light() const { return m_light; }
    QVariantMap palette() const;

    struct Palette {
        QHash<QString, QColor> colors;
        bool light = false;
    };
    static Palette readThemeColors(const QString &path);

signals:
    void changed();

private:
    QColor color(const QString &key) const;
    void reload();

    QString m_directory;
    QHash<QString, QColor> m_colors;
    bool m_light = false;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};
