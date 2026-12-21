#include "history.h"

#include "jsonstore.h"
#include "lockguard.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QUuid>

namespace opm {

QJsonObject HistoryEvent::toJson() const
{
    QJsonObject o;
    o.insert("id", id);
    o.insert("pluginId", pluginId);
    o.insert("pluginName", pluginName);
    o.insert("origin", origin);
    o.insert("action", action);
    o.insert("backupArchive", backupArchive.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(backupArchive));
    o.insert("timestamp", timestamp);
    o.insert("version", version.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(version));
    o.insert("status", status);
    o.insert("error", error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(error));
    if (!detail.isEmpty())
        o.insert("detail", detail);
    if (!logs.isEmpty())
        o.insert("logs", logsToJson(logs));
    return o;
}

HistoryEvent HistoryEvent::fromJson(const QJsonObject &o)
{
    HistoryEvent e;
    e.id = o.value("id").toString();
    e.pluginId = o.value("pluginId").toString();
    e.pluginName = o.value("pluginName").toString();
    e.origin = o.value("origin").toString();
    e.action = o.value("action").toString();
    e.backupArchive = o.value("backupArchive").toString();
    e.timestamp = o.value("timestamp").toString();
    e.version = o.value("version").toString();
    e.status = o.value("status").toString();
    e.error = o.value("error").toString();
    e.detail = o.value("detail").toString();
    e.logs = logsFromJson(o.value("logs").toArray());
    return e;
}

QString HistoryStore::makeId()
{
    return QStringLiteral("evt-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool HistoryStore::isValidAction(const QString &action)
{
    static const QStringList actions{"installed", "enabled", "disabled_and_uninstalled",
                                     "disabled_local", "disabled_builtin",
                                     "backed_up_and_deleted", "backed_up", "restored"};
    return actions.contains(action);
}

bool HistoryStore::isValidStatus(const QString &status)
{
    return status == "success" || status == "failed";
}

bool HistoryStore::read(QVector<HistoryEvent> *events, QString *error) const
{
    events->clear();
    const JsonReadResult read = readJsonFile(m_config.historyPath());
    if (read.missing)
        return true;
    if (!read.ok) {
        if (error)
            *error = read.error;
        return false;
    }
    if (!read.doc.isObject()) {
        if (error)
            *error = QStringLiteral("history.json root is not an object");
        return false;
    }
    const QJsonValue eventsValue = read.doc.object().value("events");
    if (eventsValue.isUndefined() || eventsValue.isNull())
        return true;
    if (!eventsValue.isArray()) {
        if (error)
            *error = QStringLiteral("history.json events is not an array");
        return false;
    }
    const QJsonArray arr = eventsValue.toArray();
    events->reserve(arr.size());
    for (const QJsonValue &v : arr)
        if (v.isObject())
            events->append(HistoryEvent::fromJson(v.toObject()));
    return true;
}

bool HistoryStore::appendLocked(const HistoryEvent &event, QString *error) const
{
    QVector<HistoryEvent> events;
    QString readError;
    if (!read(&events, &readError)) {
        if (error)
            *error = readError;
        return false;
    }
    events.prepend(event);
    QJsonArray arr;
    for (const HistoryEvent &e : events)
        arr.append(e.toJson());
    QJsonObject root;
    root.insert("schemaVersion", 1);
    root.insert("events", arr);
    return writeJsonAtomic(m_config.historyPath(), QJsonDocument(root), error);
}

bool HistoryStore::appendWithLock(const HistoryEvent &event, QString *error) const
{
    LockGuard lock(m_config);
    QString lockError;
    if (!lock.acquire(&lockError, nullptr)) {
        if (error)
            *error = lockError;
        return false;
    }
    return appendLocked(event, error);
}

} // namespace opm
