#pragma once

#include "paths.h"
#include "types.h"

#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace opm {

struct LocalPlugin {
    QString id;
    QString dirName;
    QString path;
    QString manifestPath;
    QString name;
    QString description;
    QString version;
    QString author;
    QString license;
    QString homepage;
    QStringList kinds;
    bool isSymlink = false;
    QString symlinkTarget;
    QString gitRemote;
    bool hasGit = false;
    bool inPluginsDir = false;
    bool discovered = false;
    bool enabled = false;
    bool active = false;
    bool canDisable = false;
    bool firstParty = false;
    QString clonedFrom;
    bool manifestValid = false;

    bool installed() const { return inPluginsDir || discovered; }
};

struct LocalScanResult {
    QMap<QString, LocalPlugin> byId;
    QStringList warnings;
    bool discoveryOk = true;
};

// Reads local plugin state from the user plugins directory (directories and
// symlinks), `omarchy plugin list --json` and, for discovered plugins outside
// the plugins directory such as built-ins, `omarchy plugin catalog`.
class LocalScanner {
public:
    explicit LocalScanner(const Config &config) : m_config(config) {}

    LocalScanResult scan(CommandLogs *logs = nullptr) const;

    static QString readGitRemote(const QString &pluginDir);
    static bool readManifest(const QString &dirPath, LocalPlugin *plugin, QString *error = nullptr);
    static QString deriveKindLabel(const QStringList &kinds);

private:
    Config m_config;
};

} // namespace opm
