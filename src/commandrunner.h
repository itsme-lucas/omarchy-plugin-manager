#pragma once

#include "types.h"

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

namespace opm {

struct CommandResult {
    bool started = false;
    bool normalExit = false;
    int exitCode = -1;
    QString stdoutText;
    QString stderrText;
    QString error;

    bool ok() const { return started && normalExit && exitCode == 0; }
};

// Runs one external program with an explicit argument list (never a shell),
// captures stdout/stderr/exit code, and appends a structured log entry.
class CommandRunner {
public:
    static CommandResult run(const QString &step, const QString &program, const QStringList &args,
                             CommandLogs *logs = nullptr, int timeoutMs = 120000,
                             const QString &workingDirectory = {}, bool recordLog = true,
                             const QProcessEnvironment &environment = QProcessEnvironment());
};

} // namespace opm
