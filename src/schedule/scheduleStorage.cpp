#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QStatusBar>

namespace
{
    // 文字列リストを時間割保存用のJSON配列に変換する
    QJsonArray scheduleStringListToJsonArray(const QStringList &values)
    {
        QJsonArray array;

        for (const QString &value : values)
        {
            array.append(value);
        }

        return array;
    }

    // JSONオブジェクト内の配列から文字列リストを取得する
    QStringList scheduleStringListFromJsonArray(
        const QJsonObject &root,
        const QString &key)
    {
        QStringList values;
        const QJsonArray array = root.value(key).toArray();

        for (const QJsonValue &value : array)
        {
            values << value.toString().trimmed();
        }

        return values;
    }

}

namespace
{
    constexpr const char *kScheduleFileExtension = ".schedule"; // 時間割ファイルの拡張子
}

// 現在の時間割を保存用JSONへ変換する
QString MainWindow::scheduleToJson() const
{
    QJsonArray daysArray;

    for (const QVector<TeacherColumn> &day : currentWeek.columns)
    {
        QJsonArray teachersArray;

        for (const TeacherColumn &teacher : day)
        {
            QJsonObject teacherObject;
            teacherObject["teacherName"] = teacher.teacherName;

            QJsonArray periodsArray;

            for (const QVector<LessonData> &periodLessons : teacher.lessons)
            {
                QJsonArray studentArray;

                for (const LessonData &lesson : periodLessons)
                {
                    const QJsonDocument lessonDocument =
                        QJsonDocument::fromJson(lessonToJson(lesson).toUtf8());

                    studentArray.append(lessonDocument.object());
                }

                periodsArray.append(studentArray);
            }

            teacherObject["lessons"] = periodsArray;
            teachersArray.append(teacherObject);
        }

        daysArray.append(teachersArray);
    }

    QJsonObject root;
    root["version"] = DataIntegrity::ScheduleVersion;
    root["monday"] = currentWeek.monday.toString("yyyy-MM-dd");
    root["days"] = scheduleStringListToJsonArray(currentWeek.days);
    root["periods"] = scheduleStringListToJsonArray(currentWeek.periods);
    root["schedule"] = daysArray;
    const QJsonObject sent = currentWeek.sentStudents.toJson();
    if (!sent.isEmpty()) root["sentStudents"] = sent;

    return QString::fromUtf8(
        QJsonDocument(root).toJson(QJsonDocument::Compact));
}

// 保存用JSONを時間割データと見出しへ変換する
std::optional<ScheduleWeek> MainWindow::jsonToScheduleData(const QString &json) const
{
    if (!DataIntegrity::validDocument(json.toUtf8(), "schedule")) return std::nullopt;
    const QJsonObject root = QJsonDocument::fromJson(json.toUtf8()).object();
    ScheduleWeek loaded;
    loaded.monday = QDate::fromString(root.value("monday").toString(), "yyyy-MM-dd");
    loaded.days = scheduleStringListFromJsonArray(root, "days");
    loaded.periods = scheduleStringListFromJsonArray(root, "periods");
    loaded.sentStudents = StudentSchedule::SentStudents::fromJson(root.value("sentStudents").toObject());
    for (const QJsonValue &day : root.value("schedule").toArray())
    {
        QVector<TeacherColumn> columns;
        for (const QJsonValue &value : day.toArray())
        {
            const QJsonObject object = value.toObject();
            TeacherColumn teacher;
            teacher.teacherName = object.value("teacherName").toString();
            for (const QJsonValue &period : object.value("lessons").toArray())
            {
                QVector<LessonData> lessons;
                if (period.isArray())
                {
                    for (const QJsonValue &item : period.toArray())
                    {
                        LessonData lesson;
                        if (!jsonToLesson(QString::fromUtf8(QJsonDocument(item.toObject()).toJson()), &lesson)) return std::nullopt;
                        lessons.append(lesson);
                    }
                }
                else
                {
                    const QJsonObject legacy = period.toObject();
                    LessonData first;
                    if (!jsonToLesson(QString::fromUtf8(QJsonDocument(legacy).toJson()), &first)) return std::nullopt;
                    lessons.append(first);
                    LessonData second;
                    second.studentName = legacy.value("student2Name").toString();
                    second.studentGrade = legacy.value("student2Grade").toString();
                    second.subject = legacy.value("student2Subject").toString();
                    lessons.append(second);
                }
                // 現在の人数設定を超えた実データは切り捨てず、読込を中止する。
                for (int i = MaxStudentPerTeacher; i < lessons.size(); ++i)
                    if (!lessonDataIsEmpty(lessons[i]) || lessons[i].maxStudents != 0) return std::nullopt;
                lessons.resize(MaxStudentPerTeacher);
                teacher.lessons.append(lessons);
            }
            columns.append(teacher);
        }
        loaded.columns.append(std::move(columns));
    }
    return loaded;
}

// 表示中の週は編集中の値を返し、別の週は保存基準を更新せずに読み込む。
std::optional<ScheduleWeek> MainWindow::scheduleWeekFor(const QDate &monday) const
{
    const QDate targetMonday = mondayOf(monday);
    if (targetMonday == currentWeek.monday) return currentWeek;

    QByteArray bytes;
    if (!readDataFile(scheduleFilePath(targetMonday), &bytes, false)) return std::nullopt;
    auto loaded = jsonToScheduleData(QString::fromUtf8(bytes));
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

        if (loadScheduleFromFilePath(filePath))
        {
            activateMainTab(ui->scheduleTab, "startup-schedule-file");
            statusBar()->showMessage(
                lastScheduleLoadCreated
                    ? "読み込めない時間割をバックアップし、同じ週を新規作成しました"
                : DataIntegrity::isPathInsideDirectory(filePath, safeStorage.backupDirectory())
                    ? "バックアップを読み込みました。保存すると通常の週ファイルへ復元します"
                    : "時間割を読み込みました",
                4000);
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
    auto loaded = jsonToScheduleData(QString::fromUtf8(bytes));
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
    QByteArray bytes;
    if (!readDataFile(filePath, &bytes))
    {
        const QString baseName = QFileInfo(filePath).completeBaseName();
        const QDate inferredMonday = QDate::fromString(baseName.left(10), "yyyy-MM-dd");
        return createNewScheduleAfterFailedLoad(filePath, inferredMonday);
    }

    auto loaded = jsonToScheduleData(QString::fromUtf8(bytes));
    if (!loaded)
    {
        QMessageBox::warning(this, "読み込みエラー", "時間割の形式・週の日付・最大生徒数の設定が合いません。元ファイルと表示中の時間割を保持します。");
        return false;
    }

    const QString absolutePath = QFileInfo(filePath).absoluteFilePath();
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
