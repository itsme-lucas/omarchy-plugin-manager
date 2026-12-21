#include "commandrunner.h"

#include "paths.h"

#include <QProcess>

namespace opm {

QJsonArray logsToJson(const CommandLogs &logs)
{
    QJsonArray arr;
    for (const CommandLog &log : logs)
        arr.append(log.toJson());
    return arr;
}

CommandLogs logsFromJson(const QJsonArray &arr)
{
    CommandLogs logs;
    logs.reserve(arr.size());
    for (const QJsonValue &v : arr)
        if (v.isObject())
            logs.append(CommandLog::fromJson(v.toObject()));
    return logs;
}

CommandResult CommandRunner::run(const QString &step, const QString &program, const QStringList &args,
                                 CommandLogs *logs, int timeoutMs, const QString &workingDirectory,
                                 bool recordLog, const QProcessEnvironment &environment)
{
    CommandResult res;
    QProcess process;
    if (!workingDirectory.isEmpty())
        process.setWorkingDirectory(workingDirectory);
    if (!environment.isEmpty())
        process.setProcessEnvironment(environment);
    process.setProgram(program);
    process.setArguments(args);
    process.start();

    if (!process.waitForStarted(5000)) {
        res.started = false;
        res.exitCode = -1;
        res.error = process.errorString();
        res.stderrText = res.error;
    } else {
        res.started = true;
        if (!process.waitForFinished(timeoutMs)) {
            process.kill();
            process.waitForFinished(2000);
            res.exitCode = -1;
            res.normalExit = false;
            res.error = QStringLiteral("command timed out after %1 ms").arg(timeoutMs);
        } else {
            res.normalExit = process.exitStatus() == QProcess::NormalExit;
            res.exitCode = process.exitCode();
            if (!res.normalExit)
                res.error = QStringLiteral("command crashed");
        }
        res.stdoutText = QString::fromUtf8(process.readAllStandardOutput());
        res.stderrText = QString::fromUtf8(process.readAllStandardError());
    }

    if (recordLog && logs) {
        CommandLog log;
        log.step = step;
        log.command = displayCommand(program, args);
        log.argv = QStringList{program} + args;
        log.exitCode = res.exitCode;
        log.stdoutText = res.stdoutText;
        log.stderrText = res.stderrText;
        log.started = res.started;
        log.error = res.error;
        logs->append(log);
    }
    return res;
}

} // namespace opm
