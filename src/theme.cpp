// Theme watching follows Omacut (MIT, David Heinemeier Hansson) and the
// Omarchy app template: re-arm a QFileSystemWatcher after every change and
// read the palette Omarchy publishes at current/theme/colors.toml.
#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace {

// Without Omarchy: a dark surface and Omarchy's fallback yellow accent.
const QHash<QString, QColor> &fallbackColors()
{
    static const QHash<QString, QColor> colors{
        {"accent", QColor("#FFD60A")},   {"background", QColor("#0e0e10")},
        {"foreground", QColor("#e6e6e9")}, {"selection", QColor("#3a3a40")},
        {"muted", QColor("#5c5c66")},    {"red", QColor("#f7768e")},
        {"green", QColor("#9ece6a")},    {"yellow", QColor("#e0af68")},
        {"orange", QColor("#ff9e64")},   {"blue", QColor("#7aa2f7")},
        {"magenta", QColor("#bb9af7")},  {"cyan", QColor("#7dcfff")},
    };
    return colors;
}

// Older and hand-made themes name some colors differently. Each key takes the
// first of its other names the theme has, in the order Omarchy's color
// resolver tries them.
const QList<QStringList> &aliases()
{
    static const QList<QStringList> list{
        {"background", "bg", "color0"},
        {"foreground", "fg", "color7"},
        {"red", "color1"},
        {"green", "color2"},
        {"yellow", "color3"},
        {"blue", "color4"},
        {"magenta", "color5", "purple"},
        {"cyan", "color6"},
        {"muted", "color8", "dark_foreground"},
        {"selection", "selection_background", "color8", "background"},
        {"orange", "yellow"},
    };
    return list;
}

double luminance(const QColor &c)
{
    auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}

// Linear sRGB interpolation; weightA is how much of `a` is in the result.
QColor mixColors(const QColor &a, const QColor &b, double weightA)
{
    const double w = qBound(0.0, weightA, 1.0);
    return QColor::fromRgbF(a.redF() * w + b.redF() * (1.0 - w),
                            a.greenF() * w + b.greenF() * (1.0 - w),
                            a.blueF() * w + b.blueF() * (1.0 - w));
}

QString hex(const QColor &c)
{
    return c.name(QColor::HexRgb);
}

} // namespace

Theme::Theme(const QString &currentDirectory, QObject *parent)
    : QObject(parent),
      m_directory(currentDirectory.isEmpty() ? QDir::homePath() + "/.local/state/omarchy/current"
                                             : currentDirectory)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);
    reload();
}

// Every `key = "#rrggbb"` in colors.toml, quoted or bare, with or without a
// trailing comment, plus whether the theme is light: its `mode`, a light.mode
// file beside it, or failing both a light background, as Omarchy decides it.
Theme::Palette Theme::readThemeColors(const QString &path)
{
    Palette palette;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return palette;
    static const QRegularExpression entry(
        R"re(^\s*([a-z0-9_]+)\s*=\s*(["']?)(#[0-9a-fA-F]{6}|light|dark)\2\s*(#.*)?$)re");
    QHash<QString, QString> modes;
    while (!file.atEnd()) {
        const auto match = entry.match(QString::fromUtf8(file.readLine()).trimmed());
        if (!match.hasMatch())
            continue;
        const QString key = match.captured(1);
        const QString value = match.captured(3);
        if (value.startsWith('#'))
            palette.colors.insert(key, QColor(value));
        else
            modes.insert(key, value);
    }
    for (const QStringList &names : aliases()) {
        for (const QString &name : names.mid(1)) {
            if (!palette.colors.contains(names.first()) && palette.colors.contains(name)) {
                palette.colors.insert(names.first(), palette.colors.value(name));
                break;
            }
        }
    }

    QString mode = modes.value("mode", modes.value("theme_type"));
    if (mode.isEmpty() && QFileInfo::exists(QFileInfo(path).absolutePath() + "/light.mode"))
        mode = "light";
    if (mode.isEmpty() && palette.colors.contains("background")) {
        const QColor background = palette.colors.value("background");
        mode = background.red() + background.green() + background.blue() > 382 ? "light" : "dark";
    }
    palette.light = mode == "light";
    return palette;
}

QColor Theme::color(const QString &key) const
{
    const auto it = m_colors.constFind(key);
    if (it != m_colors.constEnd())
        return *it;
    return fallbackColors().value(key, fallbackColors().value("foreground"));
}

QVariantMap Theme::palette() const
{
    const QColor background = color("background");
    const QColor foreground = color("foreground");
    const QColor accent = color("accent");
    const bool isLight = m_light;

    // Surfaces and borders are derived from the theme's own foreground and
    // background so every Omarchy theme (including custom ones) gets a
    // consistent, readable hierarchy.
    const QColor surface = mixColors(foreground, background, isLight ? 0.03 : 0.06);
    const QColor surfaceAlt = mixColors(foreground, background, isLight ? 0.075 : 0.12);
    const QColor border = mixColors(foreground, background, isLight ? 0.26 : 0.34);
    const QColor textMuted = mixColors(foreground, background, 0.68);
    const QColor accentSoft = mixColors(accent, background, isLight ? 0.20 : 0.28);
    const QColor accentForeground = luminance(accent) > 0.179 ? QColor("black") : QColor("white");

    // Status fills are soft tints of the theme's own ANSI colors over its
    // background. The theme foreground stays readable on every one of them
    // in both dark and light modes; badges keep their shape and hierarchy.
    const double tint = isLight ? 0.22 : 0.24;
    const QColor success = mixColors(color("green"), background, tint);
    const QColor warning = mixColors(color("yellow"), background, tint);
    const QColor danger = mixColors(color("red"), background, tint);
    const QColor info = mixColors(color("cyan"), background, tint);
    const QColor lavender = mixColors(color("magenta"), background, tint);
    const QColor peach = mixColors(color("orange"), background, tint);

    QVariantMap p;
    p.insert(QStringLiteral("background"), hex(background));
    p.insert(QStringLiteral("surface"), hex(surface));
    p.insert(QStringLiteral("surfaceAlt"), hex(surfaceAlt));
    p.insert(QStringLiteral("border"), hex(border));
    p.insert(QStringLiteral("text"), hex(foreground));
    p.insert(QStringLiteral("textMuted"), hex(textMuted));
    p.insert(QStringLiteral("accent"), hex(accent));
    p.insert(QStringLiteral("accentForeground"), hex(accentForeground));
    p.insert(QStringLiteral("accentSoft"), hex(accentSoft));
    p.insert(QStringLiteral("success"), hex(success));
    p.insert(QStringLiteral("warning"), hex(warning));
    p.insert(QStringLiteral("danger"), hex(danger));
    p.insert(QStringLiteral("info"), hex(info));
    p.insert(QStringLiteral("lavender"), hex(lavender));
    p.insert(QStringLiteral("peach"), hex(peach));
    return p;
}

void Theme::reload()
{
    const auto watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);

    // A theme switch replaces files and symlinks, so watch the parent and the
    // nearest existing ancestor as well, then re-arm after every change.
    // Installing or switching Omarchy later is picked up without a restart.
    QString ancestor = m_directory;
    while (!QFileInfo::exists(ancestor) && ancestor != QLatin1String("/"))
        ancestor = QFileInfo(ancestor).absolutePath();
    QStringList candidates{ancestor, QFileInfo(ancestor).absolutePath(), m_directory,
                           m_directory + "/theme", m_directory + "/theme/colors.toml",
                           m_directory + "/theme/light.mode", m_directory + "/theme.name",
                           m_directory + "/theme.generation"};
    candidates.removeDuplicates();
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path))
            m_watcher.addPath(path);
    }

    const Palette parsed = readThemeColors(m_directory + "/theme/colors.toml");
    const bool light = parsed.colors.isEmpty() ? false : parsed.light;
    if (parsed.colors != m_colors || light != m_light) {
        m_colors = parsed.colors;
        m_light = light;
        emit changed();
    }
}
