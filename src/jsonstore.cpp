#include "jsonstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace opm {

JsonReadResult readJsonFile(const QString &path)
{
    JsonReadResult result;
    QFile file(path);
    if (!file.exists()) {
        result.missing = true;
        result.error = QStringLiteral("file does not exist: %1").arg(path);
        return result;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("cannot open %1: %2").arg(path, file.errorString());
        return result;
    }
    result.raw = file.readAll();
    QJsonParseError parseError{};
    result.doc = QJsonDocument::fromJson(result.raw, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        result.error = QStringLiteral("invalid JSON in %1: %2").arg(path, parseError.errorString());
        return result;
    }
    result.ok = true;
    return result;
}

bool writeBytesAtomic(const QString &path, const QByteArray &bytes, QString *error)
{
    const QFileInfo info(path);
    const QString dir = info.absolutePath();
    if (!QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("cannot create directory %1").arg(dir);
        return false;
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = QStringLiteral("cannot open %1 for writing: %2").arg(path, file.errorString());
        return false;
    }
    const qint64 written = file.write(bytes);
    if (written != bytes.size()) {
        if (error)
            *error = QStringLiteral("short write to %1: %2").arg(path, file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error)
            *error = QStringLiteral("cannot commit %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

bool writeJsonAtomic(const QString &path, const QJsonDocument &doc, QString *error)
{
    return writeBytesAtomic(path, doc.toJson(QJsonDocument::Indented), error);
}

} // namespace opm
