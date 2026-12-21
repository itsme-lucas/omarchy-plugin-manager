#include "cli/cli.h"

#include <QCoreApplication>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("omarchy-pm"));
    QCoreApplication::setApplicationVersion(QStringLiteral(OMARCHY_PM_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("omarchy-plugin-manager"));
    return opm::Cli::run(argc, argv);
}
