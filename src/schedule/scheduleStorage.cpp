#include "mainwindow.h"
#include "scheduleWeekJson.h"
#include "ui_mainwindow.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QScopedValueRollback>
#include <QStatusBar>
#include <QThread>
#include <QTimer>

namespace
{
    constexpr const char *kScheduleFileExtension = ".schedule"; // 時間割ファイルの拡張子
}

// 保存・比較に使う週全体のCompact JSONを返す。
QString MainWindow::scheduleToJson() const
{
    return QString::fromUtf8(ScheduleWeekJson::encode(currentWeek));
}

// 表示中の週は編集中の値を返し、別の週は保存基準を更新せずに読み込む。
std::optional<ScheduleWeek> MainWindow::scheduleWeekFor(const QDate &monday) const
{
    const QDate targetMonday = mondayOf(monday);
    if (targetMonday == currentWeek.monday) return currentWeek;

    QByteArray bytes;
    if (!readDataFile(scheduleFilePath(targetMonday), &bytes, false)) return std::nullopt;
    auto loaded = ScheduleWeekJson::decode(bytes, MaxStudentPerTeacher);
    if (!loaded || loaded->monday != targetMonday) return std::nullopt;
    return loaded;
}

// 読み込みに成功した週の表示・保存先・送信状態を同時に切り替える。
void MainWindow::applyLoadedSchedule(ScheduleWeek loaded, const QString &path)
{
    currentWeek = std::move(loaded);
    activeSchedulePath = path;
    scheduleBaseline = scheduleToJson();

    renderTable();
    clearCellEditHistory();
}

// 起動時に指定された時間割または今週の時間割を開く
void MainWindow::loadLatestSchedule()
{
    if (!startupScheduleFilePath.trimmed().isEmpty())
    {
        const QString filePath = startupScheduleFilePath;
        startupScheduleFilePath.clear();

        if (openScheduleFile(filePath))
        {
            activateMainTab(ui->scheduleTab, "startup-schedule-file");
            return;
        }
    }

    currentWeek.monday =
        startupScheduleMonday.isValid()
            ? startupScheduleMonday
            : mondayOf(QDate::currentDate());

    if (!loadScheduleFromFile(currentWeek.monday))
    {
        if (QFile::exists(scheduleFilePath(currentWeek.monday)))
        {
            currentWeek.monday = QDate();
            activeSchedulePath.clear();
            initializeTable();
            renderTable();
            statusBar()->showMessage("時間割を開けませんでした。別の週またはバックアップを確認してください。");
            return;
        }
        activeSchedulePath = scheduleFilePath(currentWeek.monday);
        initializeTable();
        renderTable();
        clearCellEditHistory();

        statusBar()->showMessage(
            currentWeek.monday.toString("yyyy年M月d日") + "の週を新規作成しました",
            2000);
        return;
    }

    statusBar()->showMessage(
        lastScheduleLoadCreated
            ? "読み込めない時間割をバックアップし、同じ週を新規作成しました"
            : currentWeek.monday.toString("yyyy年M月d日") + "の週を読み込みました",
        lastScheduleLoadCreated ? 4000 : 2000);
    clearCellEditHistory();
}

// 読み込めない時間割を退避し、同じ週の空の時間割を保存可能な状態で表示する
bool MainWindow::createNewScheduleAfterFailedLoad(const QString &filePath, const QDate &targetMonday)
{
    if (!targetMonday.isValid() || targetMonday.dayOfWeek() != 1) return false;

    const QString absolutePath = QFileInfo(filePath).absoluteFilePath();
    const QString savePath =
        DataIntegrity::isPathInsideDirectory(absolutePath, safeStorage.backupDirectory())
            ? scheduleFilePath(targetMonday)
            : absolutePath;
    QString error;
    if (!safeStorage.prepareRestoreTarget(savePath, &error))
    {
        QMessageBox::warning(this, "新規作成エラー", error);
        return false;
    }

    currentWeek.monday = targetMonday;
    activeSchedulePath = savePath;
    initializeTable();
    renderTable();
    clearCellEditHistory();
    lastScheduleLoadCreated = true;
    return true;
}

// 指定週の時間割ファイルを現在の画面へ読み込む
bool MainWindow::loadScheduleFromFile(const QDate &monday)
{
    lastScheduleLoadCreated = false;
    const QDate targetMonday = mondayOf(monday);
    const QString filePath = scheduleFilePath(targetMonday);
    QFile file(filePath);

    if (!file.exists())
    {
        return false;
    }

    QByteArray bytes;
    if (!readDataFile(filePath, &bytes)) return createNewScheduleAfterFailedLoad(filePath, targetMonday);
    auto loaded = ScheduleWeekJson::decode(bytes, MaxStudentPerTeacher);
    if (!loaded || loaded->monday != targetMonday)
    {
        QMessageBox::warning(this, "読み込みエラー", "時間割の形式・週の日付・最大生徒数の設定が合いません。元ファイルと表示中の時間割を保持します。");
        return false;
    }

    applyLoadedSchedule(std::move(*loaded), filePath);
    return true;
}

// 任意のパスにある時間割ファイルを読み込む
bool MainWindow::loadScheduleFromFilePath(const QString &filePath)
{
    lastScheduleLoadCreated = false;
    const QFileInfo info(filePath);
    if (!info.isFile())
    {
        QMessageBox::warning(this, "読み込みエラー", "時間割ファイルが見つかりません。\n" + filePath);
        return false;
    }

    QByteArray bytes;
    QString error;
    if (!safeStorage.read(filePath, &bytes, &error))
    {
        QMessageBox::warning(this, "読み込みエラー", error);
        const QDate inferredMonday = QDate::fromString(info.completeBaseName().left(10), "yyyy-MM-dd");
        return QFileInfo(filePath).isFile() && createNewScheduleAfterFailedLoad(filePath, inferredMonday);
    }

    auto loaded = ScheduleWeekJson::decode(bytes, MaxStudentPerTeacher);
    if (!loaded)
    {
        QMessageBox::warning(this, "読み込みエラー", "時間割の形式・週の日付・最大生徒数の設定が合いません。元ファイルと表示中の時間割を保持します。");
        return false;
    }

    const QString absolutePath = info.absoluteFilePath();
    QString savePath = absolutePath;
    if (DataIntegrity::isPathInsideDirectory(absolutePath, safeStorage.backupDirectory()))
    {
        savePath = scheduleFilePath(loaded->monday);
        QString error;
        if (!safeStorage.prepareRestoreTarget(savePath, &error))
        {
            QMessageBox::warning(this, "復元準備エラー", error);
            return false;
        }
    }

    applyLoadedSchedule(std::move(*loaded), savePath);
    return true;
}

// ファイルを指定して表示を差し替える前に、編集中のデータと履歴を確認する。
bool MainWindow::confirmScheduleFileLoad()
{
    return confirmSaveScheduleChanges("時間割の読み込み") &&
        confirmClearCellEditHistory("時間割の読み込み");
}

// パスの取得方法にかかわらず、未反映入力の確認から結果表示まで同じ手順で進める。
bool MainWindow::openScheduleFile(const QString &filePath)
{
    if (heldScheduleInput && !confirmDiscardHeldInput("時間割を読み込み")) return false;
    if (!loadScheduleFromFilePath(filePath)) return false;

    statusBar()->showMessage(
        lastScheduleLoadCreated
            ? "読み込めない時間割をバックアップし、同じ週を新規作成しました"
        : DataIntegrity::isPathInsideDirectory(filePath, safeStorage.backupDirectory())
            ? "バックアップを読み込みました。保存すると通常の週ファイルへ復元します"
            : "時間割を読み込みました",
        4000);
    return true;
}

// ファイル選択画面の履歴は、アプリ内の選択で開いたときだけ更新する。
void MainWindow::loadScheduleButton()
{
    if (closingWindow || handlingExternalLaunch || loadingScheduleFile) return;
    const QScopedValueRollback<bool> loading(loadingScheduleFile, true);
    if (!confirmScheduleFileLoad()) return;

    const QString filePath = QFileDialog::getOpenFileName(
        this, "時間割を読み込み",
        lastDialogDirectory("lastScheduleOpenDirectory", schedulesDirPath()),
        "時間割 (*.schedule)");
    if (!filePath.isEmpty() && openScheduleFile(filePath))
        rememberDialogDirectory("lastScheduleOpenDirectory", filePath);
}

// IPCの受信処理では、起動要求をキューに積むだけにする。
bool MainWindow::enqueueExternalLaunch(const QString &filePath)
{
    if (closingWindow || pendingLaunchRequests.size() >= MaxPendingLaunchRequests) return false;
    pendingLaunchRequests.enqueue(filePath);
    if (pendingLaunchRequests.size() == 1 && !handlingExternalLaunch)
        QTimer::singleShot(0, this, &MainWindow::processExternalLaunch);
    return true;
}

// モーダル画面や確認処理から戻ってから、起動要求を一件ずつ処理する。
void MainWindow::processExternalLaunch()
{
    if (loadingScheduleFile || QApplication::activeModalWidget() || QApplication::activePopupWidget() ||
        QThread::currentThread()->loopLevel() > 1)
    {
        QTimer::singleShot(100, this, &MainWindow::processExternalLaunch);
        return;
    }

    const QScopedValueRollback<bool> handling(handlingExternalLaunch, true);
    const QString filePath = pendingLaunchRequests.dequeue();
    if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
    raise();
    activateWindow();

    if (!filePath.isEmpty() && confirmScheduleFileLoad() && openScheduleFile(filePath))
        activateMainTab(ui->scheduleTab, "external-schedule-file");

    if (!pendingLaunchRequests.isEmpty())
        QTimer::singleShot(0, this, &MainWindow::processExternalLaunch);
}

// 未保存内容を確認して表示する週を切り替える
void MainWindow::switchScheduleWeek(const QDate &date)
{
    const QDate targetMonday = mondayOf(date);

    if (!targetMonday.isValid() || targetMonday == currentWeek.monday)
    {
        return;
    }

    if (!updateCell()) return;

    if (!confirmClearCellEditHistory("週の切り替え"))
    {
        return;
    }

    if (!confirmSaveScheduleChanges("週の切り替え"))
    {
        return;
    }

    if (heldScheduleInput && !confirmDiscardHeldInput("週を切り替え")) return;

    if (QFile::exists(scheduleFilePath(targetMonday)))
    {
        if (!loadScheduleFromFile(targetMonday)) return;
    }
    else
    {
        currentWeek.monday = targetMonday;
        activeSchedulePath = scheduleFilePath(targetMonday);
        initializeTable();
        renderTable();
        clearCellEditHistory();

        statusBar()->showMessage(
            currentWeek.monday.toString("yyyy年M月d日") + "の週を新規作成しました",
            2000);
        return;
    }

    statusBar()->showMessage(
        lastScheduleLoadCreated
            ? "読み込めない時間割をバックアップし、同じ週を新規作成しました"
            : currentWeek.monday.toString("yyyy年M月d日") + "の週を読み込みました",
        lastScheduleLoadCreated ? 4000 : 2000);
    clearCellEditHistory();
}

// 指定日を含む週の月曜日を返す
QDate MainWindow::mondayOf(const QDate &date) const
{
    return date.addDays(1 - date.dayOfWeek());
}

// 時間割ファイルの保存フォルダを返す
QString MainWindow::schedulesDirPath() const
{
    return QCoreApplication::applicationDirPath() + "/schedules";
}

// 指定週の時間割ファイルパスを返す
QString MainWindow::scheduleFilePath(const QDate &monday) const
{
    QDir dir(schedulesDirPath());

    if (!dir.exists())
    {
        dir.mkpath(".");
    }

    return dir.filePath(monday.toString("yyyy-MM-dd") + kScheduleFileExtension);
}
