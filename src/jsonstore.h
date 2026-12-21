#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QString>

namespace opm {

struct JsonReadResult {
    bool ok = false;      // parsed fine
    bool missing = false; // file does not exist
    QJsonDocument doc;
    QByteArray raw;
    QString error;
};

// Read and parse a JSON file. Missing files are reported through `missing`,
// not as an error.
JsonReadResult readJsonFile(const QString &path);

// Ensure the parent directory exists and write through QSaveFile with direct
// fallback disabled, so a failed write never truncates an existing file.
bool writeBytesAtomic(const QString &path, const QByteArray &bytes, QString *error = nullptr);
bool writeJsonAtomic(const QString &path, const QJsonDocument &doc, QString *error = nullptr);

} // namespace opm
