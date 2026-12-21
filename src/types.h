// Shared value types for omarchy-pm-core: results, errors, plugin records,
// command logs, history events and backups.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace opm {

// Exit codes shared by the CLI and the core. The GUI only shows these errors.
enum ExitCode {
    ExitOk = 0,
    ExitUsage = 2,
    ExitBackup = 3,
    ExitExternal = 4,
};

struct ActionError {
    QString code;
    QString message;
    QJsonObject details;

    bool isSet() const { return !code.isEmpty(); }
    QJsonObject toJson() const
    {
        return QJsonObject{{"code", code}, {"message", message}, {"details", details}};
    }
};

struct ActionResult {
    bool ok = true;
    QVariantMap data;
    ActionError error;
    QStringList warnings;
    int exitCode = ExitOk;

    static ActionResult success(QVariantMap data = {}, QStringList warnings = {})
    {
        ActionResult r;
        r.ok = true;
        r.data = data;
        r.warnings = warnings;
        r.exitCode = ExitOk;
        return r;
    }

    static ActionResult failure(const QString &code, const QString &message, int exit,
                                QVariantMap details = {}, QStringList warnings = {})
    {
        ActionResult r;
        r.ok = false;
        r.error.code = code;
        r.error.message = message;
        r.error.details = QJsonObject::fromVariantMap(details);
        r.warnings = warnings;
        r.exitCode = exit;
        return r;
    }

    // The CLI's single JSON document: always ok, data, error, warnings.
    QJsonObject toEnvelope() const
    {
        QJsonObject obj;
        obj.insert("ok", ok);
        if (ok) {
            obj.insert("data", QJsonValue::fromVariant(data));
            obj.insert("error", QJsonValue::Null);
        } else {
            obj.insert("data", QJsonValue::Null);
            obj.insert("error", QJsonValue::fromVariant(error.toJson().toVariantMap()));
        }
        obj.insert("warnings", QJsonArray::fromStringList(warnings));
        return obj;
    }
};

struct CommandLog {
    QString step;
    QString command;
    QStringList argv;
    int exitCode = -1;
    QString stdoutText;
    QString stderrText;
    bool started = false;
    QString error;

    QJsonObject toJson() const
    {
        QJsonObject o;
        o.insert("step", step);
        o.insert("command", command);
        o.insert("argv", QJsonArray::fromStringList(argv));
        o.insert("exitCode", exitCode);
        o.insert("stdout", stdoutText);
        o.insert("stderr", stderrText);
        o.insert("started", started);
        if (!error.isEmpty())
            o.insert("error", error);
        return o;
    }

    static CommandLog fromJson(const QJsonObject &o)
    {
        CommandLog l;
        l.step = o.value("step").toString();
        l.command = o.value("command").toString();
        const QJsonArray arr = o.value("argv").toArray();
        for (const QJsonValue &v : arr)
            l.argv << v.toString();
        l.exitCode = o.value("exitCode").toInt(-1);
        l.stdoutText = o.value("stdout").toString();
        l.stderrText = o.value("stderr").toString();
        l.started = o.value("started").toBool(true);
        l.error = o.value("error").toString();
        return l;
    }

    QString toDisplay() const
    {
        QString out = QStringLiteral("[%1] $ %2").arg(step, command);
        if (!started)
            out += QStringLiteral("\n  (not started) %1").arg(error);
        out += QStringLiteral("\n  exit: %1").arg(exitCode);
        if (!stdoutText.trimmed().isEmpty())
            out += QStringLiteral("\n  stdout: %1").arg(stdoutText.trimmed());
        if (!stderrText.trimmed().isEmpty())
            out += QStringLiteral("\n  stderr: %1").arg(stderrText.trimmed());
        if (started && !error.isEmpty())
            out += QStringLiteral("\n  error: %1").arg(error);
        return out;
    }
};

using CommandLogs = QVector<CommandLog>;

QJsonArray logsToJson(const CommandLogs &logs);
CommandLogs logsFromJson(const QJsonArray &arr);

// A merged catalog + local plugin record. This is the exact shape returned by
// `omarchy-pm catalog list` items and `omarchy-pm status`.
struct PluginRecord {
    QString id;
    QString name;
    QString description;
    QString version;        // installed manifest version when installed, else catalog version
    QString catalogVersion; // catalog's version, empty when not catalog-listed
    QString author;
    QString repo;
    QString kind;           // catalog kind label, or a label derived from kinds
    QStringList kinds;      // manifest/discovery kinds (bar, bar-widget, menu, ...)
    QString category;
    QString origin;         // "official" or "custom"
    QString originReason;   // builtin | explicit_override | not_in_catalog | symlink | remote_mismatch | unmanaged_local | remote_match | catalog_listed
    bool installed = false;
    bool enabled = false;
    bool active = false;
    QString state;          // "enabled" | "disabled" | "not_installed"
    bool local = false;     // installed directly under the user plugins dir
    QString path;
    bool isSymlink = false;
    QString symlinkTarget;
    QString gitRemote;
    bool builtin = false;   // protected system built-in
    bool isProtected = false;
    bool canDisable = false;
    bool installAvailable = false;
    QString installCommand;
    int stars = 0;
    QString updatedAt;
    bool catalogListed = false;

    // Extra fields used internally / for debugging; also serialized.
    QString sourceType;     // "community" | "builtin" | ""
    QString manifestPath;
    QStringList tags;
    QString license;
    QString installUrl;     // validated git URL for web install, empty if unavailable
    QString installUrlError; // why installUrl is empty (not serialized)
    bool discovered = false;
    QString clonedFrom;

    QJsonObject toJson() const
    {
        QJsonObject o;
        o.insert("id", id);
        o.insert("name", name);
        o.insert("description", description);
        o.insert("version", version);
        o.insert("catalogVersion", catalogVersion);
        o.insert("author", author);
        o.insert("repo", repo);
        o.insert("kind", kind);
        o.insert("kinds", QJsonArray::fromStringList(kinds));
        o.insert("category", category);
        o.insert("origin", origin);
        o.insert("originReason", originReason);
        o.insert("installed", installed);
        o.insert("enabled", enabled);
        o.insert("active", active);
        o.insert("state", state);
        o.insert("local", local);
        o.insert("path", path);
        o.insert("isSymlink", isSymlink);
        o.insert("symlinkTarget", symlinkTarget);
        o.insert("gitRemote", gitRemote);
        o.insert("builtin", builtin);
        o.insert("protected", isProtected);
        o.insert("canDisable", canDisable);
        o.insert("installAvailable", installAvailable);
        o.insert("installCommand", installCommand);
        o.insert("stars", stars);
        o.insert("updatedAt", updatedAt);
        o.insert("catalogListed", catalogListed);
        o.insert("sourceType", sourceType);
        o.insert("manifestPath", manifestPath);
        o.insert("tags", QJsonArray::fromStringList(tags));
        o.insert("license", license);
        o.insert("installUrl", installUrl);
        o.insert("discovered", discovered);
        o.insert("clonedFrom", clonedFrom);
        return o;
    }

    QVariantMap toVariantMap() const { return toJson().toVariantMap(); }
};

} // namespace opm
