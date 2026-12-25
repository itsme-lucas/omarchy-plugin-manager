#include "cli.h"

#include "engine.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cstdio>
#include <functional>
#include <iostream>
#include <string>

#include <unistd.h>

#ifndef OMARCHY_PM_VERSION
#define OMARCHY_PM_VERSION "1.0.0"
#endif

namespace opm {

namespace {

const char *const kUsage = R"(omarchy-pm - agent-friendly Omarchy plugin manager CLI

Shares state, history, origin overrides, locks and backups with the
omarchy-plugin-manager desktop app.

Usage:
  omarchy-pm catalog list [--refresh] [--search TEXT] [--origin official|custom]
                          [--state enabled|disabled|not_installed|installed|custom]
                          [--limit N] [--offset N] [--json]
  omarchy-pm status <plugin> [--json]
  omarchy-pm enable <plugin> [--dry-run] [--yes] [--json]
  omarchy-pm disable <plugin> [--dry-run] [--yes] [--json]
  omarchy-pm delete <plugin> [--dry-run] [--yes] [--json]
  omarchy-pm origin set <plugin> <custom|official> [--dry-run] [--json]
  omarchy-pm origin clear <plugin> [--dry-run] [--json]
  omarchy-pm history list [--limit N] [--json]
  omarchy-pm backup create <plugin> [--dry-run] [--json]
  omarchy-pm backup restore <archive> [--enable] [--dry-run] [--yes] [--json]
  omarchy-pm guide [--json]

Global options:
  --json       Print one structured JSON envelope: {ok, data, error, warnings}.
               This is also the default when stdout is not a terminal.
  --no-logs    Omit data.logs from successful output (error logs are kept).
               Keeps JSON small for agents that only need state.
  --dry-run    Preview the plan. Never changes plugins, history, origin
               overrides, locks or backups.
  --yes, -y    Explicitly confirm a mutating action (required in non-interactive
               or --json mode).
  -h, --help   Show this help.
  -V, --version
               Show the version.

Agent guide:
  Run 'omarchy-pm guide' for the full agent guide (safety rules, JSON schemas,
  exit codes, copy-pasteable workflows), or read AGENT_GUIDE.md in the repo.

Exit codes:
  0  success (including idempotent no-op and dry-run)
  2  invalid arguments, missing plugin, invalid state, confirmation required
  3  backup failed or aborted (deletion/restore declined, corrupt archive)
  4  external command, network, I/O or lock error
)";

struct Options {
    bool jsonMode = false;
    bool explicitJson = false;
    bool noLogs = false;
    bool dryRun = false;
    bool yes = false;
    bool refresh = false;
    bool enableAfter = false;
    bool searchSet = false;
    bool originSet = false;
    bool stateSet = false;
    bool limitSet = false;
    bool offsetSet = false;
    QString search;
    QString originFilter;
    QString stateFilter;
    int limit = 0;
    int offset = 0;
    QStringList positional;
};

enum class Verb {
    None,
    CatalogList,
    Status,
    Enable,
    Disable,
    Delete,
    OriginSet,
    OriginClear,
    HistoryList,
    BackupCreate,
    BackupRestore,
    Guide,
};

QStringList guideCandidates()
{
    const QByteArray override = qgetenv("OMARCHY_PM_GUIDE");
    if (!override.isEmpty())
        return {QString::fromLocal8Bit(override)};
    QStringList paths;
    const QString appDir = QCoreApplication::applicationDirPath();
    paths << appDir + "/../share/doc/omarchy-plugin-manager/AGENT_GUIDE.md"
          << appDir + "/../share/omarchy-plugin-manager/AGENT_GUIDE.md"
          << QDir::homePath() + "/.local/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md"
          << QStringLiteral("/usr/share/doc/omarchy-plugin-manager/AGENT_GUIDE.md");
#ifdef OMARCHY_PM_SOURCE_DIR
    paths << QStringLiteral(OMARCHY_PM_SOURCE_DIR "/AGENT_GUIDE.md");
#endif
    paths << QDir::currentPath() + "/AGENT_GUIDE.md";
    paths.removeDuplicates();
    return paths;
}

bool isTty(int fd)
{
    return ::isatty(fd) == 1;
}

void writeOut(const QString &text)
{
    const QByteArray bytes = text.toUtf8();
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
    std::fflush(stdout);
}

void writeErr(const QString &text)
{
    const QByteArray bytes = text.toUtf8();
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr);
    std::fflush(stderr);
}

void printEnvelope(const ActionResult &result)
{
    writeOut(QString::fromUtf8(QJsonDocument(result.toEnvelope()).toJson(QJsonDocument::Compact)) + "\n");
}

QVariantMap toMap(const QVariant &value);
QVariantList toList(const QVariant &value);

QJsonObject errorEnvelope(const QString &code, const QString &message, const QVariantMap &details = {},
                          const QStringList &warnings = {})
{
    QJsonObject error;
    error.insert("code", code);
    error.insert("message", message);
    error.insert("details", QJsonValue::fromVariant(details));
    QJsonObject env;
    env.insert("ok", false);
    env.insert("data", QJsonValue::Null);
    env.insert("error", error);
    env.insert("warnings", QJsonArray::fromStringList(warnings));
    return env;
}

int emitCliError(const Options &options, const QString &code, const QString &message, int exitCode,
                 const QVariantMap &details = {}, const QStringList &warnings = {})
{
    if (options.jsonMode) {
        writeOut(QString::fromUtf8(QJsonDocument(errorEnvelope(code, message, details, warnings)).toJson(QJsonDocument::Compact)) + "\n");
    } else {
        writeErr(QStringLiteral("omarchy-pm: %1\n").arg(message));
        const QVariantList list = toList(details.value("logs"));
        for (const QVariant &entry : list) {
            const QVariantMap log = toMap(entry);
            if (log.isEmpty())
                continue;
            writeErr(QStringLiteral("  [%1] %2 (exit %3)\n")
                         .arg(log.value("step").toString(), log.value("command").toString())
                         .arg(log.value("exitCode").toInt()));
            const QString stderrText = log.value("stderr").toString().trimmed();
            if (!stderrText.isEmpty())
                writeErr(QStringLiteral("    %1\n").arg(stderrText));
        }
    }
    return exitCode;
}

QVariantMap toMap(const QVariant &value)
{
    if (!value.isValid())
        return {};
    if (value.metaType().id() == QMetaType::QVariantMap)
        return value.toMap();
    if (value.metaType().id() == QMetaType::QJsonObject)
        return value.toJsonObject().toVariantMap();
    return value.toMap();
}

QVariantList toList(const QVariant &value)
{
    if (!value.isValid())
        return {};
    if (value.metaType().id() == QMetaType::QVariantList)
        return value.toList();
    if (value.metaType().id() == QMetaType::QJsonArray)
        return value.toJsonArray().toVariantList();
    return value.toList();
}

QString firstString(const QVariantMap &map, const QStringList &keys)
{
    for (const QString &key : keys) {
        const QVariant value = map.value(key);
        if (value.isValid() && !value.toString().isEmpty())
            return value.toString();
    }
    return {};
}

QStringList firstStringList(const QVariantMap &map, const QStringList &keys)
{
    for (const QString &key : keys) {
        if (!map.contains(key))
            continue;
        const QVariantList list = toList(map.value(key));
        QStringList out;
        for (const QVariant &v : list) {
            if (v.metaType().id() == QMetaType::QVariantMap) {
                const QVariantMap m = v.toMap();
                out << firstString(m, {"command", "description", "step", "path", "text"}).trimmed();
            } else if (v.metaType().id() == QMetaType::QJsonObject) {
                const QVariantMap m = v.toJsonObject().toVariantMap();
                out << firstString(m, {"command", "description", "step", "path", "text"}).trimmed();
            } else if (!v.toString().trimmed().isEmpty()) {
                out << v.toString().trimmed();
            }
        }
        out.removeAll(QString());
        if (!out.isEmpty())
            return out;
    }
    return {};
}

QVariantMap nestedBackupMap(const QVariantMap &data)
{
    for (const QString &key : {QStringLiteral("backup"), QStringLiteral("plan"), QStringLiteral("backupPlan")}) {
        const QVariantMap nested = toMap(data.value(key));
        if (!nested.isEmpty())
            return nested;
    }
    return {};
}

QString plannedBackupPathFromData(const QVariantMap &data)
{
    const QString direct = firstString(data, {"plannedBackupPath", "backupArchive", "archivePath", "plannedArchivePath"});
    if (!direct.isEmpty())
        return direct;
    const QVariantMap backup = nestedBackupMap(data);
    const QString nested = firstString(backup, {"archivePath", "plannedBackupPath", "plannedArchivePath", "backupArchive"});
    if (!nested.isEmpty())
        return nested;
    const QVariantMap plan = toMap(data.value("plan"));
    if (!plan.isEmpty())
        return plannedBackupPathFromData(plan);
    return {};
}

QStringList planLines(const QVariantMap &data)
{
    QStringList lines;
    auto add = [&lines](const QString &label, const QString &value) {
        if (!value.isEmpty())
            lines << QStringLiteral("%1: %2").arg(label, value);
    };

    const QVariantMap backup = nestedBackupMap(data);
    add(QStringLiteral("Plugin"), firstString(data, {"pluginId", "id"}));
    add(QStringLiteral("Name"), firstString(data, {"pluginName", "name"}));
    add(QStringLiteral("Origin"), firstString(data, {"origin"}));
    add(QStringLiteral("State"), firstString(data, {"state"}));
    add(QStringLiteral("Backup archive"), plannedBackupPathFromData(data));
    add(QStringLiteral("Backup format"), firstString(data, {"format"}).isEmpty() ? firstString(backup, {"format"}) : firstString(data, {"format"}));
    add(QStringLiteral("Deletion target"), firstString(data, {"targetPath", "deletionPath", "path"}).isEmpty()
                                               ? firstString(backup, {"targetPath"})
                                               : firstString(data, {"targetPath", "deletionPath", "path"}));
    add(QStringLiteral("Deletion command"), firstString(data, {"deleteCommand", "deletionCommand"}).isEmpty()
                                                ? firstString(backup, {"deleteCommand", "deletionCommand"})
                                                : firstString(data, {"deleteCommand", "deletionCommand"}));
    add(QStringLiteral("Symlink target"), firstString(data, {"symlinkTarget"}).isEmpty()
                                              ? firstString(backup, {"symlinkTarget"})
                                              : firstString(data, {"symlinkTarget"}));
    add(QStringLiteral("Archive"), firstString(data, {"archive"}));
    add(QStringLiteral("Restore target"), firstString(data, {"restorePath", "restoredPath"}));
    const QStringList paths = firstStringList(data, {"deletionPaths", "pathsToDelete"});
    if (!paths.isEmpty())
        lines << QStringLiteral("Deletion paths: %1").arg(paths.join(QStringLiteral(", ")));
    const QStringList steps = firstStringList(data, {"plannedSteps", "steps"});
    if (!steps.isEmpty()) {
        lines << QStringLiteral("Planned steps:");
        for (const QString &step : steps)
            lines << QStringLiteral("  - %1").arg(step);
    }
    return lines;
}

QString renderLogs(const QVariantMap &data)
{
    QString out;
    const QVariantList logs = toList(data.value("logs"));
    for (const QVariant &entry : logs) {
        const QVariantMap log = toMap(entry);
        if (log.isEmpty())
            continue;
        const QString step = log.value("step").toString();
        const QString command = log.value("command").toString();
        out += QStringLiteral("[%1] $ %2\n").arg(step, command);
        const QVariantList argv = toList(log.value("argv"));
        if (!argv.isEmpty()) {
            QStringList parts;
            for (const QVariant &a : argv)
                parts << shellQuote(a.toString());
            out += QStringLiteral("  argv: %1\n").arg(parts.join(' '));
        }
        out += QStringLiteral("  exit: %1\n").arg(log.value("exitCode").toInt());
        const QString stdoutText = log.value("stdout").toString().trimmed();
        if (!stdoutText.isEmpty())
            out += QStringLiteral("  stdout: %1\n").arg(stdoutText);
        const QString stderrText = log.value("stderr").toString().trimmed();
        if (!stderrText.isEmpty())
            out += QStringLiteral("  stderr: %1\n").arg(stderrText);
        const QString errorText = log.value("error").toString().trimmed();
        if (!errorText.isEmpty())
            out += QStringLiteral("  error: %1\n").arg(errorText);
    }
    return out;
}

QString renderRecordLine(const QVariantMap &record)
{
    return QStringLiteral("%1\t%2\t%3\t%4\t%5")
        .arg(record.value("id").toString(),
             record.value("origin").toString(),
             record.value("state").toString(),
             record.value("version").toString(),
             record.value("name").toString());
}

QString renderStatus(const QVariantMap &data)
{
    const QVariantMap record = data.contains("record") ? toMap(data.value("record")) : data;
    QString out;
    const QStringList keys = {"id", "name", "version", "origin", "originReason", "state", "installed",
                              "enabled", "active", "local", "path", "isSymlink", "symlinkTarget",
                              "gitRemote", "builtin", "protected", "catalogListed", "repo",
                              "description"};
    for (const QString &key : keys) {
        if (!record.contains(key))
            continue;
        const QVariant v = record.value(key);
        QString text;
        if (v.metaType().id() == QMetaType::Bool)
            text = v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        else
            text = v.toString();
        out += QStringLiteral("%1: %2\n").arg(key, text);
    }
    return out;
}

QString renderHuman(const Verb verb, const QVariantMap &data)
{
    QString out;
    if (verb == Verb::CatalogList) {
        QVariantList records;
        for (const QString &key : {QStringLiteral("records"), QStringLiteral("plugins"), QStringLiteral("items"), QStringLiteral("results")}) {
            if (data.contains(key)) {
                records = toList(data.value(key));
                break;
            }
        }
        const QVariantMap counts = toMap(data.value("counts"));
        if (!counts.isEmpty()) {
            out += QStringLiteral("total=%1 official=%2 custom=%3 installed=%4 enabled=%5 disabled=%6 not_installed=%7\n")
                       .arg(counts.value("total").toInt())
                       .arg(counts.value("official").toInt())
                       .arg(counts.value("custom").toInt())
                       .arg(counts.value("installed").toInt())
                       .arg(counts.value("enabled").toInt())
                       .arg(counts.value("disabled").toInt())
                       .arg(counts.value("notInstalled").isValid() ? counts.value("notInstalled").toInt() : -1);
        }
        out += QStringLiteral("ID\tORIGIN\tSTATE\tVERSION\tNAME\n");
        for (const QVariant &entry : records)
            out += renderRecordLine(toMap(entry)) + "\n";
        if (records.isEmpty())
            out += QStringLiteral("(no plugins matched)\n");
        return out;
    }
    if (verb == Verb::Status)
        return renderStatus(data);
    if (verb == Verb::HistoryList) {
        QVariantList events;
        for (const QString &key : {QStringLiteral("events"), QStringLiteral("history"), QStringLiteral("records")}) {
            if (data.contains(key)) {
                events = toList(data.value(key));
                break;
            }
        }
        out += QStringLiteral("TIMESTAMP\tSTATUS\tORIGIN\tACTION\tPLUGIN\tVERSION\tBACKUP\n");
        for (const QVariant &entry : events) {
            const QVariantMap e = toMap(entry);
            out += QStringLiteral("%1\t%2\t%3\t%4\t%5\t%6\t%7\n")
                       .arg(e.value("timestamp").toString(),
                            e.value("status").toString(),
                            e.value("origin").toString(),
                            e.value("action").toString(),
                            e.value("pluginId").toString(),
                            e.value("version").toString(),
                            e.value("backupArchive").toString());
        }
        if (events.isEmpty())
            out += QStringLiteral("(no history yet)\n");
        return out;
    }

    const QString message = firstString(data, {"message", "summary"});
    if (!message.isEmpty())
        out += message + "\n";
    const QStringList lines = planLines(data);
    for (const QString &line : lines)
        out += line + "\n";
    if (data.contains("record"))
        out += renderStatus(data);
    out += renderLogs(data);
    if (out.isEmpty() && !data.isEmpty()) {
        const QJsonObject obj = QJsonObject::fromVariantMap(data);
        out += QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    }
    return out;
}

int emitResult(const Verb verb, const ActionResult &result, const Options &options)
{
    ActionResult visible = result;
    if (options.noLogs && visible.ok)
        visible.data.remove(QStringLiteral("logs"));
    if (options.jsonMode) {
        printEnvelope(visible);
        return visible.exitCode;
    }
    if (!options.jsonMode) {
        for (const QString &warning : visible.warnings)
            writeErr(QStringLiteral("warning: %1\n").arg(warning));
    }
    if (visible.ok) {
        writeOut(renderHuman(verb, visible.data));
        return visible.exitCode;
    }
    writeErr(QStringLiteral("omarchy-pm: %1\n").arg(visible.error.message));
    if (!visible.error.code.isEmpty())
        writeErr(QStringLiteral("error code: %1\n").arg(visible.error.code));
    const QVariantMap details = visible.error.details.toVariantMap();
    const QStringList lines = planLines(details);
    for (const QString &line : lines)
        writeErr(QStringLiteral("  %1\n").arg(line));
    const QString logs = renderLogs(details);
    if (!logs.isEmpty())
        writeErr(logs);
    return visible.exitCode;
}

bool parseNonNegativeInt(const QString &raw, int *out)
{
    bool ok = false;
    const int value = raw.toInt(&ok);
    if (!ok || value < 0)
        return false;
    *out = value;
    return true;
}

bool parseOptions(const QStringList &args, Options *options, QString *errorCode, QString *errorMessage)
{
    auto fail = [&](const QString &code, const QString &message) {
        *errorCode = code;
        *errorMessage = message;
        return false;
    };

    for (int i = 0; i < args.size(); ++i) {
        const QString arg = args.at(i);
        auto needValue = [&](QString *value) -> bool {
            if (i + 1 >= args.size())
                return fail(QStringLiteral("missing_option_value"), QStringLiteral("option %1 requires a value").arg(arg));
            *value = args.at(++i);
            return true;
        };
        if (arg == "--") {
            for (int j = i + 1; j < args.size(); ++j)
                options->positional << args.at(j);
            break;
        }
        if (arg == "--json") {
            options->explicitJson = true;
            options->jsonMode = true;
        } else if (arg == "--no-logs") {
            options->noLogs = true;
        } else if (arg == "--dry-run") {
            options->dryRun = true;
        } else if (arg == "--yes" || arg == "-y") {
            options->yes = true;
        } else if (arg == "--refresh") {
            options->refresh = true;
        } else if (arg == "--enable") {
            options->enableAfter = true;
        } else if (arg == "--search") {
            if (!needValue(&options->search))
                return false;
            options->searchSet = true;
        } else if (arg.startsWith("--search=")) {
            options->search = arg.mid(QStringLiteral("--search=").size());
            options->searchSet = true;
        } else if (arg == "--origin") {
            if (!needValue(&options->originFilter))
                return false;
            options->originSet = true;
        } else if (arg.startsWith("--origin=")) {
            options->originFilter = arg.mid(QStringLiteral("--origin=").size());
            options->originSet = true;
        } else if (arg == "--state") {
            if (!needValue(&options->stateFilter))
                return false;
            options->stateSet = true;
        } else if (arg.startsWith("--state=")) {
            options->stateFilter = arg.mid(QStringLiteral("--state=").size());
            options->stateSet = true;
        } else if (arg == "--limit") {
            QString raw;
            if (!needValue(&raw))
                return false;
            if (!parseNonNegativeInt(raw, &options->limit))
                return fail(QStringLiteral("invalid_argument"), QStringLiteral("--limit must be a non-negative integer"));
            options->limitSet = true;
        } else if (arg.startsWith("--limit=")) {
            if (!parseNonNegativeInt(arg.mid(QStringLiteral("--limit=").size()), &options->limit))
                return fail(QStringLiteral("invalid_argument"), QStringLiteral("--limit must be a non-negative integer"));
            options->limitSet = true;
        } else if (arg == "--offset") {
            QString raw;
            if (!needValue(&raw))
                return false;
            if (!parseNonNegativeInt(raw, &options->offset))
                return fail(QStringLiteral("invalid_argument"), QStringLiteral("--offset must be a non-negative integer"));
            options->offsetSet = true;
        } else if (arg.startsWith("--offset=")) {
            if (!parseNonNegativeInt(arg.mid(QStringLiteral("--offset=").size()), &options->offset))
                return fail(QStringLiteral("invalid_argument"), QStringLiteral("--offset must be a non-negative integer"));
            options->offsetSet = true;
        } else if (arg.startsWith("-")) {
            return fail(QStringLiteral("unknown_option"), QStringLiteral("unknown option: %1").arg(arg));
        } else {
            options->positional << arg;
        }
    }

    if (options->originSet && options->originFilter != "official" && options->originFilter != "custom")
        return fail(QStringLiteral("invalid_argument"), QStringLiteral("--origin must be 'official' or 'custom'"));
    if (options->stateSet) {
        static const QStringList allowed = {"enabled", "disabled", "not_installed", "installed", "custom", "custom_local"};
        if (!allowed.contains(options->stateFilter))
            return fail(QStringLiteral("invalid_argument"),
                        QStringLiteral("--state must be one of: enabled, disabled, not_installed, installed, custom"));
    }
    return true;
}

Verb resolveVerb(const QStringList &p, QString *errorCode, QString *errorMessage, QString *specific)
{
    auto fail = [&](const QString &msg) {
        *errorCode = QStringLiteral("invalid_arguments");
        *errorMessage = msg;
        return Verb::None;
    };
    if (p.isEmpty())
        return fail(QStringLiteral("missing command; run 'omarchy-pm --help'"));
    const QString first = p.at(0);
    if (first == "catalog") {
        if (p.size() != 2 || p.at(1) != "list")
            return fail(QStringLiteral("usage: omarchy-pm catalog list [options]"));
        *specific = QStringLiteral("catalog list");
        return Verb::CatalogList;
    }
    if (first == "status") {
        if (p.size() != 2)
            return fail(QStringLiteral("usage: omarchy-pm status <plugin> [--json]"));
        *specific = p.at(1);
        return Verb::Status;
    }
    if (first == "enable") {
        if (p.size() != 2)
            return fail(QStringLiteral("usage: omarchy-pm enable <plugin> [--dry-run] [--yes] [--json]"));
        *specific = p.at(1);
        return Verb::Enable;
    }
    if (first == "disable") {
        if (p.size() != 2)
            return fail(QStringLiteral("usage: omarchy-pm disable <plugin> [--dry-run] [--yes] [--json]"));
        *specific = p.at(1);
        return Verb::Disable;
    }
    if (first == "delete" || first == "remove") {
        if (p.size() != 2)
            return fail(QStringLiteral("usage: omarchy-pm delete <plugin> [--dry-run] [--yes] [--json]"));
        *specific = p.at(1);
        return Verb::Delete;
    }
    if (first == "origin") {
        if (p.size() == 4 && p.at(1) == "set") {
            if (p.at(3) != "custom" && p.at(3) != "official")
                return fail(QStringLiteral("usage: omarchy-pm origin set <plugin> <custom|official> [--dry-run] [--json]"));
            *specific = p.at(2);
            return Verb::OriginSet;
        }
        if (p.size() == 3 && p.at(1) == "clear") {
            *specific = p.at(2);
            return Verb::OriginClear;
        }
        return fail(QStringLiteral("usage: omarchy-pm origin set <plugin> <custom|official> | origin clear <plugin>"));
    }
    if (first == "history") {
        if (p.size() != 2 || p.at(1) != "list")
            return fail(QStringLiteral("usage: omarchy-pm history list [--limit N] [--json]"));
        *specific = QStringLiteral("history list");
        return Verb::HistoryList;
    }
    if (first == "guide") {
        if (p.size() != 1)
            return fail(QStringLiteral("usage: omarchy-pm guide [--json]"));
        return Verb::Guide;
    }
    if (first == "backup") {
        if (p.size() == 3 && p.at(1) == "create") {
            *specific = p.at(2);
            return Verb::BackupCreate;
        }
        if (p.size() == 3 && p.at(1) == "restore") {
            *specific = p.at(2);
            return Verb::BackupRestore;
        }
        return fail(QStringLiteral("usage: omarchy-pm backup create <plugin> | backup restore <archive> [options]"));
    }
    return fail(QStringLiteral("unknown command: %1 (run 'omarchy-pm --help')").arg(first));
}

QString confirmText(const QString &actionLabel, const ActionResult &plan)
{
    QString out = QStringLiteral("About to %1.\n").arg(actionLabel);
    for (const QString &warning : plan.warnings)
        out += QStringLiteral("WARNING: %1\n").arg(warning);
    const QStringList lines = planLines(plan.data);
    for (const QString &line : lines)
        out += QStringLiteral("  %1\n").arg(line);
    return out;
}

template <typename PlanFn, typename RealFn>
int runGated(const Verb verb, const Options &options, const QString &actionLabel, bool interactive,
             PlanFn planFn, RealFn realFn, int abortExitCode)
{
    if (options.dryRun) {
        ActionResult planned = planFn();
        if (planned.ok) {
            planned.data.insert("dryRun", true);
            if (!planned.data.contains("warnings"))
                planned.data.insert("warnings", planned.warnings);
        }
        return emitResult(verb, planned, options);
    }

    if (options.yes) {
        ActionOptions actionOptions;
        actionOptions.dryRun = false;
        actionOptions.confirmed = true;
        return emitResult(verb, realFn(actionOptions), options);
    }

    if (!interactive || options.jsonMode) {
        // Let the engine return its canonical confirmation_required plan.
        ActionOptions actionOptions;
        actionOptions.dryRun = false;
        actionOptions.confirmed = false;
        return emitResult(verb, realFn(actionOptions), options);
    }

    ActionResult plan = planFn();
    if (!plan.ok)
        return emitResult(verb, plan, options);
    writeErr(QStringLiteral("omarchy-pm: %1\n").arg(confirmText(actionLabel, plan)));
    writeErr(QStringLiteral("Proceed? [y/N] "));
    std::string answer;
    if (!std::getline(std::cin, answer))
        answer.clear();
    const QString trimmed = QString::fromStdString(answer).trimmed().toLower();
    if (trimmed == "y" || trimmed == "yes") {
        ActionOptions actionOptions;
        actionOptions.dryRun = false;
        actionOptions.confirmed = true;
        actionOptions.plannedBackupPath = plannedBackupPathFromData(plan.data);
        return emitResult(verb, realFn(actionOptions), options);
    }
    ActionResult aborted = ActionResult::failure(QStringLiteral("aborted"),
                                                 QStringLiteral("Aborted by user; nothing was changed."),
                                                 abortExitCode,
                                                 QVariantMap{{"plan", plan.data}, {"logs", plan.data.value("logs")}});
    return emitResult(verb, aborted, options);
}

} // namespace

int Cli::run(int argc, char **argv)
{
    Q_UNUSED(argc);
    Q_UNUSED(argv);
    QStringList args = QCoreApplication::arguments();
    if (!args.isEmpty())
        args.removeFirst();

    Options options;
    options.explicitJson = args.contains(QStringLiteral("--json"));
    options.jsonMode = options.explicitJson || !isTty(STDOUT_FILENO);
    const bool interactive = isTty(STDIN_FILENO) && isTty(STDOUT_FILENO) && !options.jsonMode;

    if (args.contains(QStringLiteral("--version")) || args.contains(QStringLiteral("-V"))) {
        if (options.explicitJson) {
            ActionResult r = ActionResult::success(QVariantMap{{"name", "omarchy-pm"}, {"version", QStringLiteral(OMARCHY_PM_VERSION)}});
            printEnvelope(r);
        } else {
            writeOut(QStringLiteral("omarchy-pm %1\n").arg(QStringLiteral(OMARCHY_PM_VERSION)));
        }
        return ExitOk;
    }
    if (args.contains(QStringLiteral("--help")) || args.contains(QStringLiteral("-h"))
        || (!args.isEmpty() && args.first() == QStringLiteral("help"))) {
        writeOut(QString::fromUtf8(kUsage));
        return ExitOk;
    }

    QString parseCode;
    QString parseMessage;
    if (!parseOptions(args, &options, &parseCode, &parseMessage))
        return emitCliError(options, parseCode, parseMessage, ExitUsage);

    QString verbErrorCode;
    QString verbErrorMessage;
    QString subject;
    const Verb verb = resolveVerb(options.positional, &verbErrorCode, &verbErrorMessage, &subject);
    if (verb == Verb::None)
        return emitCliError(options, verbErrorCode, verbErrorMessage, ExitUsage);

    // Reject options that do not belong to the chosen command. This catches
    // agent mistakes such as --refresh on status instead of silently ignoring.
    auto reject = [&](const QString &flag) {
        return emitCliError(options, QStringLiteral("invalid_option"),
                            QStringLiteral("%1 is not valid for this command").arg(flag), ExitUsage);
    };
    if (options.enableAfter && verb != Verb::BackupRestore)
        return reject(QStringLiteral("--enable"));
    if (options.searchSet && verb != Verb::CatalogList)
        return reject(QStringLiteral("--search"));
    if (options.originSet && verb != Verb::CatalogList)
        return reject(QStringLiteral("--origin"));
    if (options.stateSet && verb != Verb::CatalogList)
        return reject(QStringLiteral("--state"));
    if (options.refresh && verb != Verb::CatalogList)
        return reject(QStringLiteral("--refresh"));
    if (options.offsetSet && verb != Verb::CatalogList)
        return reject(QStringLiteral("--offset"));
    if (options.limitSet && verb != Verb::CatalogList && verb != Verb::HistoryList)
        return reject(QStringLiteral("--limit"));
    if (verb == Verb::Guide
        && (options.dryRun || options.yes || options.refresh || options.enableAfter || options.searchSet
            || options.originSet || options.stateSet || options.limitSet || options.offsetSet)) {
        return emitCliError(options, QStringLiteral("invalid_option"),
                            QStringLiteral("guide only accepts --json and --no-logs"), ExitUsage);
    }

    Engine engine;

    switch (verb) {
    case Verb::CatalogList: {
        ActionResult result = engine.catalogList(options.refresh, options.search, options.originFilter,
                                                 options.stateFilter, options.limit, options.offset,
                                                 !options.dryRun);
        if (options.dryRun && result.ok)
            result.data.insert("dryRun", true);
        return emitResult(verb, result, options);
    }
    case Verb::Status:
        return emitResult(verb, engine.status(subject), options);
    case Verb::HistoryList:
        return emitResult(verb, engine.historyList(options.limit), options);
    case Verb::Enable: {
        return runGated(
            verb, options, QStringLiteral("enable plugin '%1'").arg(subject), interactive,
            [&]() { return engine.enable(subject, ActionOptions{true, false, {}}); },
            [&](const ActionOptions &ao) { return engine.enable(subject, ao); }, ExitUsage);
    }
    case Verb::Disable: {
        return runGated(
            verb, options, QStringLiteral("disable plugin '%1'").arg(subject), interactive,
            [&]() { return engine.disable(subject, ActionOptions{true, false, {}}); },
            [&](const ActionOptions &ao) { return engine.disable(subject, ao); }, ExitUsage);
    }
    case Verb::Delete: {
        return runGated(
            verb, options, QStringLiteral("delete custom plugin '%1' (backup first)").arg(subject), interactive,
            [&]() { return engine.deletePlugin(subject, ActionOptions{true, false, {}}); },
            [&](const ActionOptions &ao) { return engine.deletePlugin(subject, ao); }, ExitBackup);
    }
    case Verb::BackupCreate: {
        // Creating a backup is non-destructive and needs no confirmation gate.
        ActionOptions actionOptions;
        actionOptions.dryRun = options.dryRun;
        actionOptions.confirmed = true;
        ActionResult result = engine.backupCreate(subject, actionOptions);
        if (options.dryRun && result.ok)
            result.data.insert("dryRun", true);
        return emitResult(verb, result, options);
    }
    case Verb::BackupRestore: {
        return runGated(
            verb, options, QStringLiteral("restore backup archive '%1'").arg(subject), interactive,
            [&]() { return engine.backupRestore(subject, options.enableAfter, ActionOptions{true, false, {}}); },
            [&](const ActionOptions &ao) { return engine.backupRestore(subject, options.enableAfter, ao); },
            ExitBackup);
    }
    case Verb::OriginSet: {
        ActionResult result = engine.setOrigin(subject, options.positional.at(3), options.dryRun);
        if (options.dryRun && result.ok)
            result.data.insert("dryRun", true);
        return emitResult(verb, result, options);
    }
    case Verb::OriginClear: {
        ActionResult result = engine.clearOrigin(subject, options.dryRun);
        if (options.dryRun && result.ok)
            result.data.insert("dryRun", true);
        return emitResult(verb, result, options);
    }
    case Verb::Guide: {
        const QStringList candidates = guideCandidates();
        QString found;
        for (const QString &candidate : candidates) {
            const QFileInfo info(candidate);
            if (info.exists() && info.isFile()) {
                found = info.canonicalFilePath();
                if (found.isEmpty())
                    found = info.absoluteFilePath();
                break;
            }
        }
        if (found.isEmpty()) {
            return emitCliError(options, QStringLiteral("guide_not_found"),
                                QStringLiteral("AGENT_GUIDE.md was not found; set OMARCHY_PM_GUIDE or reinstall the CLI"),
                                ExitExternal, {{"searched", candidates}});
        }
        QFile file(found);
        if (!file.open(QIODevice::ReadOnly)) {
            return emitCliError(options, QStringLiteral("io_error"),
                                QStringLiteral("cannot read AGENT_GUIDE.md at %1: %2").arg(found, file.errorString()),
                                ExitExternal, {{"path", found}});
        }
        const QString content = QString::fromUtf8(file.readAll());
        if (options.jsonMode) {
            ActionResult result = ActionResult::success({{"path", found}, {"content", content}});
            return emitResult(Verb::Guide, result, options);
        }
        writeOut(content);
        if (!content.endsWith('\n'))
            writeOut(QStringLiteral("\n"));
        return ExitOk;
    }
    case Verb::None:
        break;
    }
    return emitCliError(options, QStringLiteral("usage"), QStringLiteral("invalid command"), ExitUsage);
}

} // namespace opm
