#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "engine.h"

// Flat list model for the Catalog view. Filtering happens in Backend so this
// model always holds exactly the rows currently visible.
class PluginListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        NameRole,
        VersionRole,
        CatalogVersionRole,
        DescriptionRole,
        AuthorRole,
        RepoRole,
        KindRole,
        KindsRole,
        CategoryRole,
        OriginRole,
        OriginReasonRole,
        InstalledRole,
        EnabledRole,
        ActiveRole,
        StateRole,
        LocalRole,
        PathRole,
        IsSymlinkRole,
        SymlinkTargetRole,
        GitRemoteRole,
        BuiltinRole,
        IsProtectedRole,
        CanDisableRole,
        InstallAvailableRole,
        InstallCommandRole,
        StarsRole,
        UpdatedAtRole,
        CatalogListedRole,
        SourceTypeRole,
        ManifestPathRole,
        TagsRole,
        LicenseRole,
        InstallUrlRole,
        DiscoveredRole,
        ClonedFromRole,
    };
    Q_ENUM(Roles)

    explicit PluginListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRecords(const QVector<opm::PluginRecord> &records);
    int count() const { return m_records.size(); }

private:
    QVector<opm::PluginRecord> m_records;
};

// QML-facing controller for the desktop app. All engine work runs on worker
// threads via QtConcurrent; results are applied on the GUI thread.
class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(PluginListModel *pluginModel READ pluginModel CONSTANT)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY filtersChanged)
    Q_PROPERTY(QString originFilter READ originFilter WRITE setOriginFilter NOTIFY filtersChanged)
    Q_PROPERTY(QString stateFilter READ stateFilter WRITE setStateFilter NOTIFY filtersChanged)
    Q_PROPERTY(int visibleCount READ visibleCount NOTIFY filtersChanged)
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY busyChanged)
    Q_PROPERTY(bool refreshing READ refreshing NOTIFY busyChanged)
    Q_PROPERTY(bool actionBusy READ actionBusy NOTIFY busyChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(QString noticeText READ noticeText NOTIFY stateChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logsChanged)
    Q_PROPERTY(QStringList warnings READ warnings NOTIFY logsChanged)
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantMap selectedPlugin READ selectedPlugin NOTIFY selectedChanged)

    Q_PROPERTY(bool dialogOpen READ dialogOpen NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogKind READ dialogKind NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogTitle READ dialogTitle NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogMessage READ dialogMessage NOTIFY dialogChanged)
    Q_PROPERTY(QVariantList dialogFields READ dialogFields NOTIFY dialogChanged)
    Q_PROPERTY(QStringList dialogWarnings READ dialogWarnings NOTIFY dialogChanged)
    Q_PROPERTY(QVariantList dialogSteps READ dialogSteps NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogLogText READ dialogLogText NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogErrorText READ dialogErrorText NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogConfirmLabel READ dialogConfirmLabel NOTIFY dialogChanged)
    Q_PROPERTY(bool dialogHasConfirm READ dialogHasConfirm NOTIFY dialogChanged)
    Q_PROPERTY(QString dialogArchivePath READ dialogArchivePath NOTIFY dialogChanged)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    PluginListModel *pluginModel() { return &m_model; }
    QString searchText() const { return m_searchText; }
    QString originFilter() const { return m_originFilter; }
    QString stateFilter() const { return m_stateFilter; }
    int visibleCount() const { return m_filtered.size(); }
    QVariantMap counts() const { return m_counts; }
    bool loading() const { return m_loading; }
    bool refreshing() const { return m_refreshing; }
    bool actionBusy() const { return m_actionBusy; }
    bool busy() const { return m_loading || m_refreshing || m_actionBusy; }
    QString statusText() const { return m_statusText; }
    QString errorText() const { return m_errorText; }
    QString noticeText() const { return m_noticeText; }
    QString logText() const { return m_logText; }
    QStringList warnings() const { return m_warnings; }
    QVariantList history() const { return m_history; }
    QVariantMap selectedPlugin() const { return m_selectedPlugin; }

    bool dialogOpen() const { return m_dialogOpen; }
    QString dialogKind() const { return m_dialogKind; }
    QString dialogTitle() const { return m_dialogTitle; }
    QString dialogMessage() const { return m_dialogMessage; }
    QVariantList dialogFields() const { return m_dialogFields; }
    QStringList dialogWarnings() const { return m_dialogWarnings; }
    QVariantList dialogSteps() const { return m_dialogSteps; }
    QString dialogLogText() const { return m_dialogLogText; }
    QString dialogErrorText() const { return m_dialogErrorText; }
    QString dialogConfirmLabel() const { return m_dialogConfirmLabel; }
    bool dialogHasConfirm() const { return m_dialogHasConfirm; }
    QString dialogArchivePath() const { return m_dialogArchivePath; }

    // Re-read the environment-derived config (used by tests before initialize).
    void reloadConfig();

public slots:
    void setSearchText(const QString &text);
    void setOriginFilter(const QString &filter);
    void setStateFilter(const QString &filter);

    Q_INVOKABLE void initialize();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void clearFilters();
    Q_INVOKABLE void selectPlugin(const QString &pluginId);

    Q_INVOKABLE void requestEnable(const QString &pluginId);
    Q_INVOKABLE void requestDisable(const QString &pluginId);
    Q_INVOKABLE void requestDelete(const QString &pluginId);
    Q_INVOKABLE void requestBackup(const QString &pluginId);
    Q_INVOKABLE void requestReenable(const QString &pluginId);

    Q_INVOKABLE void confirmPending();
    Q_INVOKABLE void closeDialog();

    Q_INVOKABLE void openArchive(const QString &archivePath);
    Q_INVOKABLE void openArchiveFolder(const QString &archivePath);
    Q_INVOKABLE void openBackupsFolder();

signals:
    void filtersChanged();
    void stateChanged();
    void busyChanged();
    void logsChanged();
    void historyChanged();
    void selectedChanged();
    void dialogChanged();

private:
    struct Pending {
        QString kind; // enable | disable | delete | restore
        QString pluginId;
        QString archivePath;
        bool enableAfter = false;
        QVariantMap plan;
    };

    void rebuildFiltered();
    void applySnapshot(const opm::MergedState &state, const QVariantList &historyEvents,
                       bool updateHistory, bool updateLogs);
    void setLogs(const QVariantList &logs, const QStringList &warnings, const QString &errorText);
    void updateSelected(const QString &id);
    void startLoad(bool forceRefresh, bool quick, bool autoRefreshAfterQuick = false);
    void startPlan(const QString &kind, const QString &pluginId);
    void startAction(const QString &kind, const QString &pluginId, const QString &archivePath,
                     bool enableAfter, bool confirmed, const Pending &pending);
    void showConfirmDialog(const QVariantMap &plan, const QStringList &warnings, const Pending &pending,
                           const QVariantList &logs);
    void showResultDialog(const QString &title, const QString &message, const QVariantList &fields,
                          const QStringList &warnings, const QVariantList &steps,
                          const QVariantList &logs, const QString &archivePath = QString());
    void showErrorDialog(const QString &title, const QString &message, const QString &errorCode,
                         const QVariantMap &details, const QStringList &warnings,
                         const QVariantList &logs);
    void resetDialog();
    void showOpenError(const QString &message, const QString &path);
    bool confirmLabelFor(const QString &kind, QString *label) const;

    opm::Config m_config;
    PluginListModel m_model;
    QVector<opm::PluginRecord> m_records;
    QVector<opm::PluginRecord> m_filtered;
    QString m_searchText;
    QString m_originFilter = QStringLiteral("all");
    QString m_stateFilter = QStringLiteral("all");
    QVariantMap m_counts;
    QVariantList m_history;
    QVariantList m_logs;
    QStringList m_warnings;
    QString m_logText;
    QString m_errorText;
    QString m_noticeText;
    QString m_statusText;
    QString m_selectedPluginId;
    QVariantMap m_selectedPlugin;

    bool m_initialized = false;
    bool m_loading = false;
    bool m_refreshing = false;
    bool m_actionBusy = false;
    int m_stateVersion = 0;

    bool m_dialogOpen = false;
    QString m_dialogKind;
    QString m_dialogTitle;
    QString m_dialogMessage;
    QVariantList m_dialogFields;
    QStringList m_dialogWarnings;
    QVariantList m_dialogSteps;
    QString m_dialogLogText;
    QString m_dialogErrorText;
    QString m_dialogConfirmLabel;
    bool m_dialogHasConfirm = false;
    QString m_dialogArchivePath;

    Pending m_pending;
};
