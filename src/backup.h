#pragma once

#include "paths.h"
#include "types.h"

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace opm {

struct BackupMetadata {
    QString pluginId;
    QString pluginName;
    QString origin;        // "custom" | "official"
    QString version;
    QString originalPath;
    bool isSymlink = false;
    QString symlinkTarget;
    QString createdAt;
    QString format;        // "tar.xz" or "7z"

    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &o, BackupMetadata *meta, QString *error = nullptr);
};

struct BackupPlan {
    QString archivePath;   // final archive path (in backupDir)
    QString format;        // "tar.xz" or "7z" (empty when tools unavailable)
    QString sidecarPath;   // archivePath + ".meta.json"
    QString pluginId;
    QString targetPath;    // pluginsDir/<pluginId>
    QString deleteCommand; // rm -f -- '...' for symlinks, rm -rf -- '...' for dirs
    bool isSymlink = false;
    bool toolsAvailable = true;
    QString toolError;
    BackupMetadata metadata;
};

struct ArchiveListResult {
    bool ok = false;
    bool toolMissing = false; // true also when the tool cannot be executed (exit 4 territory)
    QStringList entries;
    QString error;
};

struct ArchiveSafetyResult {
    bool ok = true;
    bool toolMissing = false;
    bool corrupt = false; // tool ran but could not read the archive
    QString error;
};

// Backup archive handling. Preferred format is .tar.xz created with tar + xz
// -9e (LZMA2 extreme, single-threaded); fallback is .7z with 7z
// `a -t7z -m0=lzma2 -mx=9 -snl`. Archives are written to a temp file in the
// backup directory, verified (size > 0 and listable), then atomically renamed
// into place, with a JSON sidecar `<archive>.meta.json` describing the plugin.
class BackupManager {
public:
    explicit BackupManager(const Config &config) : m_config(config) {}

    // Side-effect free: checks tool availability on PATH and file name
    // collisions only. preferredArchivePath is the path shown at confirmation
    // time; it is reused when it is still valid for this plugin/format.
    BackupPlan plan(const QString &pluginId, const QString &pluginName, const QString &version,
                    const QString &origin, const QString &targetPath, bool isSymlink,
                    const QString &symlinkTarget,
                    const QDateTime &now = QDateTime::currentDateTimeUtc(),
                    const QString &preferredArchivePath = {}) const;

    // Creates, verifies and publishes the archive and sidecar. Caller holds the
    // state lock. On failure returns exit 3 (ExitBackup) and captures logs in
    // the ActionResult's data/details for the caller to include.
    ActionResult create(const BackupPlan &plan, CommandLogs *logs) const;

    // Lists entries of a .tar.xz or .7z archive. Appends the command to *logs.
    ArchiveListResult listEntries(const QString &archivePath, const QString &format,
                                  CommandLogs *logs, const QString &stepName = QStringLiteral("list_archive")) const;

    // Rejects archives containing links/special files that could escape the
    // staging directory during restore. Only regular files, directories and a
    // single top-level symlink named exactly pluginId are allowed.
    ArchiveSafetyResult checkArchiveSafety(const QString &archivePath, const QString &format,
                                           const QString &pluginId, CommandLogs *logs) const;

    // Extracts into an existing staging directory. `toolMissing` means the
    // external tool could not be found/started (exit 4); otherwise failure is
    // an archive problem (exit 3).
    bool extract(const QString &archivePath, const QString &format, const QString &stagingDir,
                 CommandLogs *logs, QString *error, bool *toolMissing = nullptr) const;

    static QString formatForArchive(const QString &archivePath);
    static QString derivePluginId(const QString &archivePath);
    static bool readSidecar(const QString &archivePath, BackupMetadata *meta, bool *exists = nullptr,
                            QString *error = nullptr);
    static bool writeSidecar(const QString &archivePath, const BackupMetadata &meta, QString *error = nullptr);
    static bool validateEntries(const QStringList &entries, const QString &pluginId, QString *error = nullptr);

    static QString findTool(const QString &name);

private:
    Config m_config;
};

} // namespace opm
