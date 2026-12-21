#pragma once

#include "paths.h"
#include "types.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace opm {

struct HistoryEvent {
    QString id;
    QString pluginId;
    QString pluginName;
    QString origin;       // "custom" or "official"
    QString action;       // installed | enabled | disabled_and_uninstalled | disabled_local |
                          // disabled_builtin | backed_up_and_deleted | backed_up | restored
    QString backupArchive; // empty -> JSON null
    QString timestamp;    // ISO-8601 UTC
    QString version;      // empty -> JSON null
    QString status;       // "success" or "failed"
    QString error;        // empty -> JSON null
    QString detail;
    CommandLogs logs;

    QJsonObject toJson() const;
    static HistoryEvent fromJson(const QJsonObject &o);
};

// Persistent history at <data dir>/history.json, newest first. The public
// appendWithLock() takes the state lock; appendLocked() is used by Engine
// while it already holds that lock for a whole operation.
class HistoryStore {
public:
    explicit HistoryStore(const Config &config) : m_config(config) {}

    bool read(QVector<HistoryEvent> *events, QString *error = nullptr) const;
    bool appendLocked(const HistoryEvent &event, QString *error = nullptr) const;
    bool appendWithLock(const HistoryEvent &event, QString *error = nullptr) const;

    static QString makeId();
    static bool isValidAction(const QString &action);
    static bool isValidStatus(const QString &status);

private:
    Config m_config;
};

} // namespace opm
