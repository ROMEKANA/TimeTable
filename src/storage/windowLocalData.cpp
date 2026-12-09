#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>
#include <QUrl>

namespace
{
    const QString stateFile = "appState.json";
    const QString settingsFile = "localSettings.json";

    // ドライブ相対パスやWindowsのカレントドライブ依存のパスは受け付けない。
    bool absoluteDirectory(const QString &path)
    {
#ifdef Q_OS_WIN
        if (path.startsWith("//"))
        {
            const QStringList parts = path.mid(2).split('/');
            return parts.size() >= 2 && !parts[0].isEmpty() && parts[0] != "?" &&
                   parts[0] != "." && !parts[1].isEmpty();
        }
        return path.size() >= 3 && path[0].isLetter() && path[1] == ':' && path[2] == '/';
#else
        return path.startsWith('/');
#endif
    }

    bool relativeDirectory(const QString &path)
    {
        return !path.isEmpty() && !path.startsWith('/') && !path.contains(':');
    }

    QString normalizedDirectory(const QString &input)
    {
        const QString path = QDir::fromNativeSeparators(input.trimmed());
        return absoluteDirectory(path) || relativeDirectory(path) ? QDir::cleanPath(path) : QString();
    }

    const QStringList pdfKeys = {"schedulePdfOutputDir", "guidanceReportPdfDir", "guidanceReportPdfOutputDir"};
    const QJsonObject pdfDefaults = {{"schedulePdfOutputDir", "schedulePDF"},
        {"guidanceReportPdfDir", "C:/SCAN"}, {"guidanceReportPdfOutputDir", "C:/SCAN/分割後"}};

    void clearPdfDialogHistory(QJsonObject *settings, const QString &key)
    {
        if (key == "schedulePdfOutputDir") settings->remove("lastSchedulePdfDirectory");
        if (key == "guidanceReportPdfDir") settings->remove("lastGuidancePdfDirectory");
    }
}

// 初回だけ共有側の旧画面状態を読み、利用できる項目を端末側へ保存する。
void MainWindow::loadApplicationState()
{
    scheduleEditLocked = true;
    QJsonObject root;
    const auto result = LocalData::readObject(localData.filePath(stateFile), &root);
    bool migrate = false;
    applicationStateReadable = result != LocalData::ReadResult::Failed;
    if (result == LocalData::ReadResult::Missing)
    {
        const auto legacy = LocalData::readObject(dataFilePath("appState"), &root);
        applicationStateReadable = legacy != LocalData::ReadResult::Failed;
        migrate = applicationStateReadable;
    }
    logTabEvent(QString("app-state load result=%1 migration=%2")
        .arg(static_cast<int>(result)).arg(migrate));

    if (scheduleEditLockedOnStartup == 0)
        scheduleEditLocked = root.value("scheduleEditLocked").toBool(true);

    const QDate savedMonday = QDate::fromString(root.value("scheduleMonday").toString(), "yyyy-MM-dd");
    if (savedMonday.isValid()) startupScheduleMonday = mondayOf(savedMonday);

    QJsonObject validated;
    if (startupScheduleMonday.isValid()) validated["scheduleMonday"] = startupScheduleMonday.toString(Qt::ISODate);
    if (root.value("scheduleEditLocked").isBool()) validated["scheduleEditLocked"] = root.value("scheduleEditLocked");

    const QByteArray geometry = QByteArray::fromBase64(root.value("windowGeometry").toString().toLatin1(),
                                                       QByteArray::AbortOnBase64DecodingErrors);
    // QtのrestoreGeometryは現在の画面外にあるウィンドウ位置も補正する。
    if (!geometry.isEmpty() && restoreGeometry(geometry))
        validated["windowGeometry"] = root.value("windowGeometry");

    QWidget *savedTab = nullptr;
    const QString tabName = root.value("mainTabName").toString();
    for (int index = 0; index < ui->mainTabWidget->count(); ++index)
    {
        QWidget *tab = ui->mainTabWidget->widget(index);
        if (tab->objectName() == tabName) savedTab = tab;
    }
    if (!savedTab) savedTab = legacyMainTab(root.value("mainTabIndex").toInt(-1));
    if (savedTab)
    {
        validated["mainTabName"] = savedTab->objectName();
        activateMainTab(savedTab, "restore-state");
    }
    if (migrate) saveLocalData(stateFile, validated, false);
}

// 現在の画面状態だけを端末側へ保存する。
bool MainWindow::saveApplicationState()
{
    // 読み込み中にアクセスできなかった状態は次回起動時に再確認する。
    if (!applicationStateReadable)
    {
        QMessageBox::warning(this, "端末設定", "画面状態を読み込めなかったため、今回の画面状態は保存されません。次回起動時に再試行します。");
        return false;
    }
    const QJsonObject state{{"scheduleMonday", scheduleMonday.toString(Qt::ISODate)},
        {"mainTabName", ui->mainTabWidget->currentWidget()->objectName()},
        {"scheduleEditLocked", scheduleEditLocked},
        {"windowGeometry", QString::fromLatin1(saveGeometry().toBase64())}};
    return saveLocalData(stateFile, state);
}

bool MainWindow::saveLocalData(const QString &name, const QJsonObject &object, bool notify)
{
    QString error;
    const bool saved = localData.writeObject(name, object, &error);
    logTabEvent(QString("local write %1 %2").arg(name, saved ? "ok" : "failed"));
    if (!saved && notify) QMessageBox::warning(this, "端末設定の保存エラー", error);
    return saved;
}

// 旧マスターの絶対パスは、この端末でフォルダーを確認できたものだけを初回に取り込む。
void MainWindow::loadLocalSettings(const QJsonObject &legacyMaster)
{
    const auto result = LocalData::readObject(localData.filePath(settingsFile), &localSettings);
    localSettingsReadable = result != LocalData::ReadResult::Failed &&
                            !(result == LocalData::ReadResult::Missing && masterLoadFailed);
    if (result != LocalData::ReadResult::Missing || masterLoadFailed) return;

    for (const QString &key : pdfKeys)
    {
        const QString path = normalizedDirectory(legacyMaster.value(key).toString());
        if (absoluteDirectory(path) && QFileInfo(path).isDir()) localSettings[key] = path;
    }
    saveLocalData(settingsFile, localSettings, false);
}

bool MainWindow::saveLocalSettings(const QJsonObject &settings, bool notify)
{
    if (!localSettingsReadable)
    {
        if (notify) QMessageBox::warning(this, "端末設定の保存エラー", "端末設定の読み込み・移行を完了できなかったため、保存を中止しました。次回起動時に再試行します。");
        return false;
    }
    if (!saveLocalData(settingsFile, settings, notify)) return false;
    localSettings = settings;
    return true;
}

// ローカルの絶対パス、共有の相対パス、従来の既定値の順で選ぶ。
QJsonObject MainWindow::withPdfDirectories(QJsonObject master) const
{
    for (const QString &key : pdfKeys)
    {
        const QString local = normalizedDirectory(localSettings.value(key).toString());
        const QString shared = normalizedDirectory(master.value(key).toString());
        if (absoluteDirectory(local)) master[key] = local;
        else if (relativeDirectory(shared)) master[key] = shared;
        else master[key] = pdfDefaults.value(key);
    }
    return master;
}

void MainWindow::applyPdfDirectories(const QJsonObject &master)
{
    const QJsonObject effective = withPdfDirectories(master);
    schedulePdfOutputDir = effective.value("schedulePdfOutputDir").toString();
    guidanceReportPdfDir = effective.value("guidanceReportPdfDir").toString();
    guidanceReportPdfOutputDir = effective.value("guidanceReportPdfOutputDir").toString();
}

// 設定画面で変更されたパスだけ保存先を決め、旧マスターの絶対パスは移行用に残す。
bool MainWindow::splitPdfDirectoryChanges(const QJsonObject &shown, const QJsonObject &original,
                                          QJsonObject *shared, QJsonObject *local) const
{
    *local = localSettings;
    for (const QString &key : pdfKeys)
    {
        const QString input = shared->take(key).toString();
        if (original.contains(key)) shared->insert(key, original.value(key));
        if (input == shown.value(key).toString()) continue;

        const QString path = normalizedDirectory(input);
        if (path.isEmpty() && !input.isEmpty()) return false;
        if (absoluteDirectory(path))
            local->insert(key, path);
        else
        {
            local->remove(key);
            if (!path.isEmpty()) shared->insert(key, path);
        }
        clearPdfDialogHistory(local, key);
    }
    return true;
}

QString MainWindow::resolvedPdfDirectory(const QString &path) const
{
    return QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(path));
}

bool MainWindow::setLocalPdfDirectory(const QString &key, const QString &directory)
{
    const QString path = normalizedDirectory(directory);
    if (!absoluteDirectory(path)) return false;
    QJsonObject changed = localSettings;
    changed[key] = path;
    clearPdfDialogHistory(&changed, key);
    return changed == localSettings || saveLocalSettings(changed);
}

QString MainWindow::lastDialogDirectory(const QString &key, const QString &fallback) const
{
    const QString directory = normalizedDirectory(localSettings.value(key).toString());
    return absoluteDirectory(directory) && QFileInfo(directory).isDir() ? directory : fallback;
}

void MainWindow::rememberDialogDirectory(const QString &key, const QString &filePath)
{
    const QString directory = QFileInfo(filePath).absolutePath();
    if (localSettings.value(key).toString() == directory) return;
    QJsonObject changed = localSettings;
    changed[key] = directory;
    if (!saveLocalSettings(changed, false))
        statusBar()->showMessage("最後に使用したフォルダーを端末設定に保存できませんでした", 3000);
}

void MainWindow::openLocalDataDirectory()
{
    const QString path = localData.directory();
    if (path.isEmpty() || !QDir().mkpath(path) || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        QMessageBox::warning(this, "端末設定", "端末設定フォルダーを開けませんでした。\n" + path);
}

void MainWindow::setupMainTabDiagnostics()
{
    ui->mainTabWidget->tabBar()->installEventFilter(this);
    tabDiagnosticsEnabled = QCoreApplication::arguments().contains("--diagnose-tabs");
    if (!tabDiagnosticsEnabled) return;

    ui->mainTabWidget->installEventFilter(this);
    previousMainTab = ui->mainTabWidget->currentWidget()->objectName();
    logTabEvent(QString("start version=%1 qt=%2 tab=%3")
        .arg(QCoreApplication::applicationVersion(), qVersion(), previousMainTab));
    connect(ui->mainTabWidget, &QTabWidget::currentChanged, this, [this](int index)
    {
        QWidget *tab = ui->mainTabWidget->widget(index);
        const QString name = tab ? tab->objectName() : QString("none");
        logTabEvent(QString("currentChanged %1 -> %2").arg(previousMainTab, name));
        previousMainTab = name;
    });
}

void MainWindow::activateMainTab(QWidget *tab, const char *reason)
{
    logTabEvent(QString("navigation %1 -> %2").arg(reason, tab->objectName()));
    ui->mainTabWidget->setCurrentWidget(tab);
}

// 画面名と処理の成否のみを記録する。次回の追記時に上限を超えたログを初期化する。
void MainWindow::logTabEvent(const QString &event) const
{
    if (!tabDiagnosticsEnabled) return;
    const QString path = localData.filePath("logs/tabs.log");
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) return;

    const QByteArray line = QString("%1 %2\n").arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs), event).toUtf8();
    QFile log(path);
    const auto mode = log.size() + line.size() > 128 * 1024 ? QIODevice::Truncate : QIODevice::Append;
    if (log.open(QIODevice::WriteOnly | mode)) log.write(line);
}
