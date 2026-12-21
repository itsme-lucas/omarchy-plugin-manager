#include "backup.h"

#include "commandrunner.h"
#include "jsonstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUuid>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace opm {

namespace {

QString stripArchiveExtension(const QString &fileName)
{
    if (fileName.endsWith(".tar.xz"))
        return fileName.left(fileName.size() - 7);
    if (fileName.endsWith(".7z"))
        return fileName.left(fileName.size() - 3);
    return {};
}

QString stripCollisionSuffix(const QString &stem)
{
    static const QRegularExpression re("^(.*)-[0-9]+$");
    const QRegularExpressionMatch m = re.match(stem);
    // Only strip a collision suffix after a timestamp, never part of the plugin id.
    if (m.hasMatch()) {
        static const QRegularExpression ts("\\d{8}T\\d{6}Z$");
        if (ts.match(m.captured(1)).hasMatch())
            return m.captured(1);
    }
    return stem;
}

QString nextFreeName(const QString &dir, const QString &preferredFileName, const QString &ext)
{
    QString base = preferredFileName;
    if (!ext.isEmpty() && base.endsWith(ext))
        base.chop(ext.size());
    base = stripCollisionSuffix(base);
    QString candidate = base + ext;
    int n = 2;
    while (QFileInfo::exists(childPath(dir, candidate))
           || QFileInfo::exists(childPath(dir, candidate) + ".meta.json")) {
        candidate = base + "-" + QString::number(n) + ext;
        ++n;
    }
    return candidate;
}

QString chooseFinalArchivePath(const QString &backupDir, const QString &preferredPath,
                               const QString &pluginId, const QString &format,
                               const QDateTime &createdAt)
{
    const QString ext = format == "tar.xz" ? ".tar.xz" : ".7z";
    const QString timestamp = createdAt.toUTC().toString("yyyyMMdd'T'HHmmss'Z'");
    static const QRegularExpression::PatternOptions opts = QRegularExpression::CaseInsensitiveOption;
    const QRegularExpression shape("^" + QRegularExpression::escape(pluginId)
                                   + "-\\d{8}T\\d{6}Z(?:-[0-9]+)?"
                                   + QRegularExpression::escape(ext) + "$", opts);
    QString preferredName;
    if (!preferredPath.isEmpty()) {
        const QFileInfo info(preferredPath);
        if (QDir::cleanPath(info.absolutePath()) == QDir::cleanPath(backupDir) && shape.match(info.fileName()).hasMatch())
            preferredName = info.fileName();
    }
    if (preferredName.isEmpty())
        preferredName = pluginId + "-" + timestamp + ext;
    return childPath(backupDir, nextFreeName(backupDir, preferredName, ext));
}

} // namespace

QJsonObject BackupMetadata::toJson() const
{
    QJsonObject o;
    o.insert("pluginId", pluginId);
    o.insert("pluginName", pluginName);
    o.insert("origin", origin);
    o.insert("version", version);
    o.insert("originalPath", originalPath);
    o.insert("isSymlink", isSymlink);
    o.insert("symlinkTarget", symlinkTarget);
    o.insert("createdAt", createdAt);
    o.insert("format", format);
    return o;
}

bool BackupMetadata::fromJson(const QJsonObject &o, BackupMetadata *meta, QString *error)
{
    BackupMetadata m;
    m.pluginId = o.value("pluginId").toString();
    if (m.pluginId.isEmpty() || !isValidPluginId(m.pluginId)) {
        if (error)
            *error = QStringLiteral("backup metadata has missing or invalid pluginId");
        return false;
    }
    m.pluginName = o.value("pluginName").toString();
    m.origin = o.value("origin").toString();
    if (m.origin != "custom" && m.origin != "official")
        m.origin = "custom";
    m.version = o.value("version").toString();
    m.originalPath = o.value("originalPath").toString();
    m.isSymlink = o.value("isSymlink").toBool();
    m.symlinkTarget = o.value("symlinkTarget").toString();
    m.createdAt = o.value("createdAt").toString();
    m.format = o.value("format").toString();
    if (meta)
        *meta = m;
    return true;
}

QString BackupManager::findTool(const QString &name)
{
    return QStandardPaths::findExecutable(name);
}

QString BackupManager::formatForArchive(const QString &archivePath)
{
    if (archivePath.endsWith(".tar.xz"))
        return QStringLiteral("tar.xz");
    if (archivePath.endsWith(".7z"))
        return QStringLiteral("7z");
    return {};
}

QString BackupManager::derivePluginId(const QString &archivePath)
{
    const QString fileName = QFileInfo(archivePath).fileName();
    const QString stem = stripArchiveExtension(fileName);
    if (stem.isEmpty())
        return {};
    static const QRegularExpression re("^(.*)-\\d{8}T\\d{6}Z(?:-[0-9]+)?$");
    const QRegularExpressionMatch m = re.match(stem);
    if (!m.hasMatch())
        return {};
    const QString id = m.captured(1);
    return isValidPluginId(id) ? id : QString();
}

bool BackupManager::readSidecar(const QString &archivePath, BackupMetadata *meta, bool *exists, QString *error)
{
    if (exists)
        *exists = false;
    const QString sidecar = archivePath + ".meta.json";
    const JsonReadResult read = readJsonFile(sidecar);
    if (read.missing)
        return true;
    if (exists)
        *exists = true;
    if (!read.ok) {
        if (error)
            *error = read.error;
        return false;
    }
    if (!read.doc.isObject()) {
        if (error)
            *error = QStringLiteral("backup sidecar is not a JSON object: %1").arg(sidecar);
        return false;
    }
    return BackupMetadata::fromJson(read.doc.object(), meta, error);
}

bool BackupManager::writeSidecar(const QString &archivePath, const BackupMetadata &meta, QString *error)
{
    return writeJsonAtomic(archivePath + ".meta.json", QJsonDocument(meta.toJson()), error);
}

bool BackupManager::validateEntries(const QStringList &entries, const QString &pluginId, QString *error)
{
    if (entries.isEmpty()) {
        if (error)
            *error = QStringLiteral("archive contains no entries");
        return false;
    }
    bool sawTop = false;
    for (QString raw : entries) {
        while (raw.endsWith('\r') || raw.endsWith('\n'))
            raw.chop(1);
        if (raw.isEmpty())
            continue;
        if (raw.startsWith('/')) {
            if (error)
                *error = QStringLiteral("archive contains an absolute path: %1").arg(raw);
            return false;
        }
        while (raw.startsWith("./"))
            raw.remove(0, 2);
        while (raw.endsWith('/'))
            raw.chop(1);
        if (raw.isEmpty()) {
            if (error)
                *error = QStringLiteral("archive contains an empty entry path");
            return false;
        }
        if (raw.contains('\\')) {
            if (error)
                *error = QStringLiteral("archive entry contains a backslash: %1").arg(raw);
            return false;
        }
        const QStringList parts = raw.split('/');
        for (const QString &part : parts) {
            if (part.isEmpty() || part == "." || part == "..") {
                if (error)
                    *error = QStringLiteral("archive entry contains an unsafe path component: %1").arg(raw);
                return false;
            }
        }
        if (parts.first() != pluginId) {
            if (error)
                *error = QStringLiteral("archive entry '%1' is outside the plugin folder '%2'").arg(raw, pluginId);
            return false;
        }
        sawTop = true;
    }
    if (!sawTop) {
        if (error)
            *error = QStringLiteral("archive contains no entries for plugin '%1'").arg(pluginId);
        return false;
    }
    return true;
}

BackupPlan BackupManager::plan(const QString &pluginId, const QString &pluginName, const QString &version,
                               const QString &origin, const QString &targetPath, bool isSymlink,
                               const QString &symlinkTarget, const QDateTime &now,
                               const QString &preferredArchivePath) const
{
    BackupPlan p;
    p.pluginId = pluginId;
    p.targetPath = targetPath;
    p.isSymlink = isSymlink;
    p.deleteCommand = (isSymlink ? QStringLiteral("rm -f -- ") : QStringLiteral("rm -rf -- "))
                      + shellQuote(targetPath);

    const bool haveTar = !findTool("tar").isEmpty();
    const bool haveXz = !findTool("xz").isEmpty();
    const bool have7z = !findTool("7z").isEmpty();
    if (haveTar && haveXz)
        p.format = QStringLiteral("tar.xz");
    else if (have7z)
        p.format = QStringLiteral("7z");
    else {
        p.toolsAvailable = false;
        p.format.clear();
        p.toolError = QStringLiteral("neither tar+xz nor 7z is available on PATH; cannot create a backup archive");
        return p;
    }
    p.archivePath = chooseFinalArchivePath(m_config.backupDir, preferredArchivePath, pluginId, p.format, now);
    p.sidecarPath = p.archivePath + ".meta.json";

    BackupMetadata meta;
    meta.pluginId = pluginId;
    meta.pluginName = pluginName;
    meta.origin = (origin == "official") ? QStringLiteral("official") : QStringLiteral("custom");
    meta.version = version;
    meta.originalPath = targetPath;
    meta.isSymlink = isSymlink;
    meta.symlinkTarget = isSymlink ? symlinkTarget : QString();
    meta.createdAt = isoTimestamp(now);
    meta.format = p.format;
    p.metadata = meta;
    return p;
}

ArchiveListResult BackupManager::listEntries(const QString &archivePath, const QString &format,
                                             CommandLogs *logs, const QString &stepName) const
{
    ArchiveListResult result;
    if (format == "tar.xz") {
        const QString tar = findTool("tar");
        if (tar.isEmpty()) {
            result.toolMissing = true;
            result.error = QStringLiteral("tar is not available on PATH");
            return result;
        }
        const CommandResult res = CommandRunner::run(stepName, tar, {"-tJf", archivePath}, logs, 120000);
        if (!res.ok()) {
            result.toolMissing = !res.started;
            result.error = res.error.isEmpty()
                               ? (res.stderrText.trimmed().isEmpty() ? QStringLiteral("tar could not list archive (exit %1)").arg(res.exitCode)
                                                                     : res.stderrText.trimmed())
                               : res.error;
            return result;
        }
        const QStringList lines = res.stdoutText.split('\n', Qt::SkipEmptyParts);
        for (const QString &line : lines)
            result.entries << line;
        result.ok = true;
        return result;
    }
    if (format == "7z") {
        const QString seven = findTool("7z");
        if (seven.isEmpty()) {
            result.toolMissing = true;
            result.error = QStringLiteral("7z is not available on PATH");
            return result;
        }
        const CommandResult res = CommandRunner::run(stepName, seven, {"l", "-slt", "-bd", archivePath}, logs, 120000);
        if (!res.ok()) {
            result.toolMissing = !res.started;
            result.error = res.error.isEmpty()
                               ? (res.stderrText.trimmed().isEmpty() ? QStringLiteral("7z could not list archive (exit %1)").arg(res.exitCode)
                                                                     : res.stderrText.trimmed())
                               : res.error;
            return result;
        }
        bool inEntries = false;
        const QStringList lines = res.stdoutText.split('\n');
        for (QString line : lines) {
            if (line.endsWith('\r'))
                line.chop(1);
            if (!inEntries) {
                if (line.startsWith("----------"))
                    inEntries = true;
                continue;
            }
            if (line.startsWith("Path = "))
                result.entries << line.mid(7);
        }
        result.ok = true;
        return result;
    }
    result.error = QStringLiteral("unsupported archive format: %1").arg(format);
    return result;
}

ArchiveSafetyResult BackupManager::checkArchiveSafety(const QString &archivePath, const QString &format,
                                                      const QString &pluginId, CommandLogs *logs) const
{
    ArchiveSafetyResult result;
    struct Block {
        QString path;
        QString attributes;
    };
    QVector<Block> blocks;

    if (format == "tar.xz") {
        const QString tar = findTool("tar");
        if (tar.isEmpty()) {
            result.ok = false;
            result.toolMissing = true;
            result.error = QStringLiteral("tar is not available on PATH");
            return result;
        }
        const CommandResult res = CommandRunner::run("inspect_layout", tar, {"-tvJf", archivePath},
                                                     logs, 120000);
        if (!res.started) {
            result.ok = false;
            result.toolMissing = true;
            result.error = res.error;
            return result;
        }
        if (!res.ok()) {
            result.ok = false;
            result.corrupt = true;
            result.error = res.stderrText.trimmed().isEmpty()
                               ? QStringLiteral("tar could not inspect archive (exit %1)").arg(res.exitCode)
                               : res.stderrText.trimmed();
            return result;
        }
        const QStringList lines = res.stdoutText.split('\n', Qt::SkipEmptyParts);
        int symlinks = 0;
        bool special = false;
        bool singleLineSymlinkForPlugin = false;
        for (QString line : lines) {
            if (line.endsWith('\r'))
                line.chop(1);
            if (line.isEmpty())
                continue;
            const QChar type = line.at(0);
            if (type == QLatin1Char('l')) {
                ++symlinks;
            } else if (type != QLatin1Char('-') && type != QLatin1Char('d')) {
                special = true;
            }
        }
        if (special) {
            result.ok = false;
            result.error = QStringLiteral("archive contains hard links or special files (only regular files, "
                                          "directories and one top-level symlink are allowed)");
            return result;
        }
        if (symlinks > 0) {
            // A backup of a symlinked plugin is a single entry: the symlink named
            // pluginId. Any other symlink could redirect later extraction writes.
            if (lines.size() == 1 && symlinks == 1) {
                const QRegularExpression nameRe("\\s" + QRegularExpression::escape(pluginId) + "\\s+->\\s");
                singleLineSymlinkForPlugin = nameRe.match(lines.first()).hasMatch();
            }
            if (!singleLineSymlinkForPlugin) {
                result.ok = false;
                result.error = QStringLiteral("archive contains symlink entries inside the plugin folder; refusing "
                                              "to extract links that could redirect writes outside the staging area");
                return result;
            }
        }
        return result;
    }

    if (format == "7z") {
        const QString seven = findTool("7z");
        if (seven.isEmpty()) {
            result.ok = false;
            result.toolMissing = true;
            result.error = QStringLiteral("7z is not available on PATH");
            return result;
        }
        const CommandResult res = CommandRunner::run("inspect_layout", seven,
                                                     {"l", "-slt", "-bd", archivePath}, logs, 120000);
        if (!res.started) {
            result.ok = false;
            result.toolMissing = true;
            result.error = res.error;
            return result;
        }
        if (!res.ok()) {
            result.ok = false;
            result.corrupt = true;
            result.error = res.stderrText.trimmed().isEmpty()
                               ? QStringLiteral("7z could not inspect archive (exit %1)").arg(res.exitCode)
                               : res.stderrText.trimmed();
            return result;
        }
        bool inEntries = false;
        Block current;
        bool haveCurrent = false;
        auto flush = [&] {
            if (haveCurrent) {
                blocks.append(current);
                current = Block();
                haveCurrent = false;
            }
        };
        const QStringList lines = res.stdoutText.split('\n');
        for (QString line : lines) {
            if (line.endsWith('\r'))
                line.chop(1);
            if (!inEntries) {
                if (line.startsWith("----------"))
                    inEntries = true;
                continue;
            }
            if (line.trimmed().isEmpty()) {
                flush();
                continue;
            }
            if (line.startsWith("Path = ")) {
                flush();
                current.path = line.mid(7);
                haveCurrent = true;
            } else if (line.startsWith("Attributes = ")) {
                current.attributes = line.mid(13);
            }
        }
        flush();

        int symlinks = 0;
        for (const Block &b : blocks) {
            const QStringList parts = b.attributes.trimmed().split(' ', Qt::SkipEmptyParts);
            const QString mode = parts.isEmpty() ? QString() : parts.last();
            if (mode.startsWith('l')) {
                ++symlinks;
            } else if (!mode.startsWith('-') && !mode.startsWith('d')) {
                result.ok = false;
                result.error = QStringLiteral("archive contains special files (mode '%1' for '%2'); only regular "
                                              "files, directories and one top-level symlink are allowed")
                                   .arg(mode, b.path);
                return result;
            }
        }
        if (symlinks > 0) {
            if (!(blocks.size() == 1 && symlinks == 1 && blocks.first().path == pluginId)) {
                result.ok = false;
                result.error = QStringLiteral("archive contains symlink entries inside the plugin folder; refusing "
                                              "to extract links that could redirect writes outside the staging area");
                return result;
            }
        }
        return result;
    }

    result.ok = false;
    result.error = QStringLiteral("unsupported archive format: %1").arg(format);
    return result;
}

bool BackupManager::extract(const QString &archivePath, const QString &format, const QString &stagingDir,
                            CommandLogs *logs, QString *error, bool *toolMissing) const
{
    if (toolMissing)
        *toolMissing = false;
    if (format == "tar.xz") {
        const QString tar = findTool("tar");
        if (tar.isEmpty()) {
            if (toolMissing)
                *toolMissing = true;
            if (error)
                *error = QStringLiteral("tar is not available on PATH");
            return false;
        }
        const CommandResult res = CommandRunner::run("restore_extract", tar,
                                                     {"-xJf", archivePath, "-C", stagingDir, "--no-same-owner"},
                                                     logs, 180000);
        if (!res.ok()) {
            if (toolMissing)
                *toolMissing = !res.started;
            if (error)
                *error = res.error.isEmpty()
                             ? (res.stderrText.trimmed().isEmpty() ? QStringLiteral("tar could not extract archive (exit %1)").arg(res.exitCode)
                                                                   : res.stderrText.trimmed())
                             : res.error;
            return false;
        }
        return true;
    }
    if (format == "7z") {
        const QString seven = findTool("7z");
        if (seven.isEmpty()) {
            if (toolMissing)
                *toolMissing = true;
            if (error)
                *error = QStringLiteral("7z is not available on PATH");
            return false;
        }
        const CommandResult res = CommandRunner::run("restore_extract", seven,
                                                     {"x", "-y", "-bd", "-o" + stagingDir, archivePath},
                                                     logs, 180000);
        if (!res.ok()) {
            if (toolMissing)
                *toolMissing = !res.started;
            if (error)
                *error = res.error.isEmpty()
                             ? (res.stderrText.trimmed().isEmpty() ? QStringLiteral("7z could not extract archive (exit %1)").arg(res.exitCode)
                                                                   : res.stderrText.trimmed())
                             : res.error;
            return false;
        }
        return true;
    }
    if (error)
        *error = QStringLiteral("unsupported archive format: %1").arg(format);
    return false;
}

ActionResult BackupManager::create(const BackupPlan &plan, CommandLogs *logs) const
{
    if (!plan.toolsAvailable || plan.format.isEmpty()) {
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     plan.toolError.isEmpty() ? QStringLiteral("backup tools are unavailable") : plan.toolError,
                                     ExitBackup, {{"logs", logsToJson(logs ? *logs : CommandLogs()).toVariantList()}});
    }
    if (!isValidPluginId(plan.pluginId) || plan.archivePath.isEmpty()) {
        return ActionResult::failure(QStringLiteral("backup_failed"), QStringLiteral("invalid backup plan"),
                                     ExitBackup);
    }
    const QString targetPath = plan.targetPath;
    const QFileInfo targetInfo(targetPath);
    if (!targetInfo.exists() && !targetInfo.isSymLink()) {
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("plugin path does not exist: %1").arg(targetPath),
                                     ExitBackup);
    }
    if (!isDirectChildOf(targetPath, m_config.pluginsDir) || targetInfo.fileName() != plan.pluginId) {
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("refusing to archive path outside the plugins directory: %1").arg(targetPath),
                                     ExitBackup);
    }
    if (!QDir().mkpath(m_config.backupDir)) {
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("cannot create backup directory %1").arg(m_config.backupDir),
                                     ExitBackup);
    }

    const bool actualSymlink = targetInfo.isSymLink();
    BackupMetadata meta = plan.metadata;
    meta.isSymlink = actualSymlink;
    meta.symlinkTarget = actualSymlink ? targetInfo.symLinkTarget() : QString();
    meta.originalPath = targetPath;

    const QString tempDir = childPath(m_config.backupDir,
                                      QStringLiteral(".omarchy-pm-tmp-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (!QDir().mkpath(tempDir)) {
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("cannot create temporary backup directory in %1").arg(m_config.backupDir),
                                     ExitBackup);
    }
    auto cleanup = [&] { QDir(tempDir).removeRecursively(); };

    QString chosenFormat;
    QString tempArchive;
    QStringList warnings;
    int exitCode = ExitBackup;
    QString errorCode = QStringLiteral("backup_failed");
    QString errorMessage;

    const QString tar = findTool("tar");
    const QString xz = findTool("xz");
    const QString seven = findTool("7z");

    // 1. Preferred: tar + xz -9e (LZMA2 extreme preset, single-threaded).
    if (!tar.isEmpty() && !xz.isEmpty()) {
        const QString tarFile = childPath(tempDir, "plugin.tar");
        const CommandResult tarRes = CommandRunner::run("backup_tar", tar,
                                                        {"-cf", tarFile, "-C", m_config.pluginsDir, "--", plan.pluginId},
                                                        logs, 180000);
        QString tarError;
        if (!tarRes.ok()) {
            tarError = tarRes.error.isEmpty()
                           ? (tarRes.stderrText.trimmed().isEmpty() ? QStringLiteral("tar failed (exit %1)").arg(tarRes.exitCode)
                                                                     : tarRes.stderrText.trimmed())
                           : tarRes.error;
        } else {
            const CommandResult xzRes = CommandRunner::run("backup_xz", xz, {"-9e", "-k", "-f", tarFile}, logs, 300000);
            QString xzError;
            if (!xzRes.ok()) {
                xzError = xzRes.error.isEmpty()
                              ? (xzRes.stderrText.trimmed().isEmpty() ? QStringLiteral("xz failed (exit %1)").arg(xzRes.exitCode)
                                                                      : xzRes.stderrText.trimmed())
                              : xzRes.error;
            } else {
                const QString xzFile = tarFile + ".xz";
                const QFileInfo xzInfo(xzFile);
                if (!xzInfo.exists() || xzInfo.size() <= 0) {
                    xzError = QStringLiteral("xz produced no output");
                } else {
                    const ArchiveListResult listed = listEntries(xzFile, "tar.xz", logs, "verify_tar");
                    if (listed.ok) {
                        chosenFormat = QStringLiteral("tar.xz");
                        tempArchive = xzFile;
                    } else {
                        xzError = listed.error;
                    }
                }
            }
            if (chosenFormat.isEmpty())
                tarError = xzError;
        }
        if (chosenFormat.isEmpty() && !seven.isEmpty())
            warnings << QStringLiteral("tar_xz_failed_falling_back_to_7z: %1").arg(tarError);
        if (chosenFormat.isEmpty() && seven.isEmpty()) {
            errorMessage = QStringLiteral("tar+xz backup failed: %1").arg(tarError);
        }
    }

    // 2. Fallback: 7z with LZMA2 Ultra (-mx=9), symlinks stored as links (-snl).
    if (chosenFormat.isEmpty() && !seven.isEmpty()) {
        const QString archive = childPath(tempDir, "plugin.7z");
        const CommandResult res = CommandRunner::run("backup_7z", seven,
                                                     {"a", "-t7z", "-m0=lzma2", "-mx=9", "-snl", "-bd", "-y", archive, plan.pluginId},
                                                     logs, 300000, m_config.pluginsDir);
        if (!res.ok()) {
            errorMessage = QStringLiteral("7z backup failed: %1")
                               .arg(res.error.isEmpty()
                                        ? (res.stderrText.trimmed().isEmpty() ? QStringLiteral("exit %1").arg(res.exitCode)
                                                                              : res.stderrText.trimmed())
                                        : res.error);
        } else {
            const QFileInfo info(archive);
            const CommandResult verify = CommandRunner::run("verify_7z", seven,
                                                            {"l", "-bd", archive}, logs, 60000);
            if (!info.exists() || info.size() <= 0) {
                errorMessage = QStringLiteral("7z produced no output");
            } else if (!verify.ok()) {
                errorMessage = QStringLiteral("7z verification failed: %1")
                                   .arg(verify.error.isEmpty() ? verify.stderrText.trimmed() : verify.error);
            } else {
                chosenFormat = QStringLiteral("7z");
                tempArchive = archive;
            }
        }
    }

    if (chosenFormat.isEmpty()) {
        cleanup();
        return ActionResult::failure(errorCode,
                                     errorMessage.isEmpty() ? QStringLiteral("backup archive could not be created") : errorMessage,
                                     exitCode,
                                     {{"logs", logsToJson(logs ? *logs : CommandLogs()).toVariantList()}}, warnings);
    }

    // Publish atomically. If the planned archive name does not match the
    // chosen format (7z fallback after a tar.xz plan), derive a .7z name.
    QString finalArchive = plan.archivePath;
    const QString expectedExt = chosenFormat == "tar.xz" ? ".tar.xz" : ".7z";
    if (!finalArchive.endsWith(expectedExt) || QDir::cleanPath(QFileInfo(finalArchive).absolutePath()) != QDir::cleanPath(m_config.backupDir)) {
        finalArchive = childPath(m_config.backupDir,
                                 nextFreeName(m_config.backupDir,
                                              plan.pluginId + "-" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd'T'HHmmss'Z'"),
                                              expectedExt));
    } else if (QFileInfo::exists(finalArchive) || QFileInfo::exists(finalArchive + ".meta.json")) {
        finalArchive = childPath(m_config.backupDir, nextFreeName(m_config.backupDir, QFileInfo(finalArchive).fileName(), expectedExt));
    }
    const QString sidecar = finalArchive + ".meta.json";
    meta.format = chosenFormat;
    meta.originalPath = targetPath;

    if (std::rename(QFile::encodeName(tempArchive).constData(), QFile::encodeName(finalArchive).constData()) != 0) {
        const QString sysError = QString::fromLocal8Bit(std::strerror(errno));
        cleanup();
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("cannot move backup archive into place: %1").arg(sysError),
                                     ExitBackup,
                                     {{"logs", logsToJson(logs ? *logs : CommandLogs()).toVariantList()}}, warnings);
    }
    QString sidecarError;
    if (!writeSidecar(finalArchive, meta, &sidecarError)) {
        QFile::remove(finalArchive);
        cleanup();
        return ActionResult::failure(QStringLiteral("backup_failed"),
                                     QStringLiteral("cannot write backup metadata sidecar: %1").arg(sidecarError),
                                     ExitBackup,
                                     {{"logs", logsToJson(logs ? *logs : CommandLogs()).toVariantList()}}, warnings);
    }
    cleanup();

    QVariantMap data;
    data.insert("action", "backup");
    data.insert("backupArchive", finalArchive);
    data.insert("archivePath", finalArchive);
    data.insert("format", chosenFormat);
    data.insert("sidecarPath", sidecar);
    data.insert("metadata", meta.toJson().toVariantMap());
    return ActionResult::success(data, warnings);
}

} // namespace opm
