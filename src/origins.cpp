#include "origins.h"

#include "jsonstore.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

namespace opm {

bool OriginStore::exists() const
{
    return QFileInfo::exists(m_config.originsPath());
}

bool OriginStore::read(QMap<QString, OriginOverride> *overrides, QString *error) const
{
    overrides->clear();
    const JsonReadResult read = readJsonFile(m_config.originsPath());
    if (read.missing)
        return true;
    if (!read.ok) {
        if (error)
            *error = read.error;
        return false;
    }
    if (!read.doc.isObject()) {
        if (error)
            *error = QStringLiteral("origins.json root is not an object");
        return false;
    }
    const QJsonValue overridesValue = read.doc.object().value("overrides");
    if (overridesValue.isUndefined() || overridesValue.isNull())
        return true;
    if (!overridesValue.isObject()) {
        if (error)
            *error = QStringLiteral("origins.json overrides is not an object");
        return false;
    }
    const QJsonObject obj = overridesValue.toObject();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        OriginOverride ov;
        if (it.value().isString()) {
            ov.origin = it.value().toString();
        } else if (it.value().isObject()) {
            const QJsonObject o = it.value().toObject();
            ov.origin = o.value("origin").toString();
            ov.updatedAt = o.value("updatedAt").toString();
        } else {
            if (error)
                *error = QStringLiteral("origins.json entry for %1 is invalid").arg(it.key());
            return false;
        }
        if (ov.origin != "custom" && ov.origin != "official") {
            if (error)
                *error = QStringLiteral("origins.json entry for %1 has invalid origin '%2'").arg(it.key(), ov.origin);
            return false;
        }
        overrides->insert(it.key(), ov);
    }
    return true;
}

bool OriginStore::write(const QMap<QString, OriginOverride> &overrides, QString *error) const
{
    QJsonObject obj;
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        QJsonObject entry;
        entry.insert("origin", it.value().origin);
        entry.insert("updatedAt", it.value().updatedAt);
        obj.insert(it.key(), entry);
    }
    QJsonObject root;
    root.insert("schemaVersion", 1);
    root.insert("overrides", obj);
    return writeJsonAtomic(m_config.originsPath(), QJsonDocument(root), error);
}

} // namespace opm
