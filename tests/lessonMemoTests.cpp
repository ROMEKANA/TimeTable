#include "mainwindow.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

namespace
{
void check(bool passed, const char *message)
{
    if (passed) return;
    std::fprintf(stderr, "lesson memo: %s\n", message);
    std::exit(1);
}

template<typename T>
T &widget(MainWindow &window, const char *name)
{
    auto *child = window.findChild<T *>(QString::fromLatin1(name));
    check(child != nullptr, name);
    return *child;
}

void put(const QString &path, const QByteArray &bytes)
{
    QString error;
    check(DataIntegrity::atomicWrite(path, bytes, &error), qPrintable(error));
}

QByteArray read(const QString &path)
{
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), qPrintable(path));
    return file.readAll();
}

// 旧時間割には参照されるべきでないメモと、登録のない生徒・教科も入れる。
QByteArray oldSchedule(const QString &monday)
{
    const auto column = [](const QString &teacher, const QString &student, const QString &subject)
    {
        const QJsonObject lesson{
            {"studentName", student}, {"studentGrade", "中1"}, {"subject", subject}, {"memo", "旧時間割のメモ"}};
        return QJsonObject{{"teacherName", teacher}, {"lessons", QJsonArray{QJsonArray{lesson}}}};
    };
    const QJsonArray firstDay{column("T1", "A", "国語"), column("T2", "B", "数学")};
    const QJsonArray secondDay{column("T3", "A", "国語"), column("T4", "Deleted", "国語")};
    return QJsonDocument(QJsonObject{
        {"version", 4}, {"monday", monday}, {"days", QJsonArray{"月", "火"}},
        {"periods", QJsonArray{"1限目"}}, {"schedule", QJsonArray{firstDay, secondDay}}
    }).toJson(QJsonDocument::Compact);
}

// 本物のダイアログはイベントループを回すので、テスト中に指定したボタンを押す。
void answerDialog(QMessageBox::StandardButton answer)
{
    QTimer::singleShot(0, [answer]()
    {
        auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        check(dialog != nullptr && dialog->button(answer) != nullptr, "expected confirmation or save error");
        dialog->button(answer)->click();
    });
}

QJsonArray studentSubjects(const QString &path)
{
    const auto groups = QJsonDocument::fromJson(read(path)).object().value("gradeStudents").toArray();
    const auto student = groups.at(0).toObject().value("students").toArray().at(0).toObject();
    check(student.value("name").toString() == "A", "student A fixture");
    return student.value("subjects").toArray();
}

void exerciseMemoEditor(const QString &studentsPath, const QString &weekPath, const QString &nextWeekPath)
{
    MainWindow window(weekPath);
    auto &table = widget<QTableWidget>(window, "scheduleTable");
    auto &memo = widget<QTextEdit>(window, "student1MemoTextEdit");
    auto &grade = widget<QComboBox>(window, "student1GradeComboBox");
    auto &name = widget<QComboBox>(window, "student1ComboBox");
    auto &subject = widget<QComboBox>(window, "student1SubjectComboBox");
    const auto button = [&window](const char *id) -> QPushButton & { return widget<QPushButton>(window, id); };

    check(memo.isEnabled() && memo.toPlainText().isEmpty(), "old schedule memo ignored, old student subject starts empty");
    check(read(weekPath) == oldSchedule("2026-09-07"), "old schedule unchanged after reading");
    memo.setPlainText("宿題を2ページ");
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(&memo, &enter);
    auto subjects = studentSubjects(studentsPath);
    check(subjects.at(0).toObject().value("lessonMemo").toString() == "宿題を2ページ", "Enter saves in viewing mode");
    check(subjects.at(2).toObject().value("lessonMemo").toString() == "重複側", "later duplicate stays unchanged");
    check(read(weekPath) == oldSchedule("2026-09-07"), "memo save does not write weekly file");
    table.setCurrentCell(0, 2);
    check(memo.toPlainText() == "宿題を2ページ", "other teacher and weekday show the same memo");
    table.setCurrentCell(0, 1);
    check(!memo.isEnabled() && memo.toPlainText().isEmpty() && !button("applyCellButton").isEnabled(), "master fallback disables memo in viewing mode");
    table.setCurrentCell(0, 3);
    check(!memo.isEnabled() && name.currentText() == "Deleted", "deleted student stays visible with disabled memo");
    table.selectionModel()->clear();
    check(!memo.isEnabled() && memo.toPlainText().isEmpty(), "no selection disables memo");

    button("scheduleEditModeButton").click();
    table.setCurrentCell(0, 1);
    check(!memo.isEnabled() && button("applyCellButton").isEnabled(), "missing memo target does not block timetable editing");
    table.setCurrentCell(0, 0);
    memo.setPlainText("国語の更新");
    subject.setCurrentText("数学");
    check(memo.toPlainText() == "数学の指示", "subject change displays existing memo before Apply");
    check(studentSubjects(studentsPath).at(0).toObject().value("lessonMemo").toString() == "国語の更新", "subject switch saves old target");
    memo.setPlainText("数学の更新");
    name.setCurrentText("B");
    check(!memo.isEnabled() && memo.toPlainText().isEmpty(), "student switch disables unregistered subject");
    check(studentSubjects(studentsPath).at(1).toObject().value("lessonMemo").toString() == "数学の更新", "student switch saves old target");
    grade.setCurrentText("中2");
    name.setCurrentText("C");
    subject.setCurrentText("数学");
    check(memo.toPlainText() == "Cの指示", "grade change resolves other student");
    grade.setCurrentText("中1");
    name.setCurrentText("A");
    subject.setCurrentText("数学");
    button("applyCellButton").click();
    button("undoButton").click();
    check(memo.toPlainText() == "国語の更新" && button("redoButton").isEnabled(), "undo follows restored subject");
    memo.setPlainText("国語の最新指示");
    button("applyCellButton").click();
    check(button("redoButton").isEnabled() && !button("undoButton").isEnabled(), "memo-only save leaves Undo and Redo intact");
    button("redoButton").click();
    check(memo.toPlainText() == "数学の更新", "redo follows subject without restoring memo value");
    button("undoButton").click();
    check(memo.toPlainText() == "国語の最新指示", "second undo retains latest memo");

    button("copyCellButton").click();
    const auto clipboardLesson = QJsonDocument::fromJson(QApplication::clipboard()->text().toUtf8()).object();
    check(clipboardLesson.value("studentName").toString() == "A" && !clipboardLesson.contains("memo"), "clipboard excludes memo");
    table.setCurrentCell(0, 2);
    button("cutCellButton").click();
    check(!memo.isEnabled(), "cut clears cell only");
    button("pasteCellButton").click();
    check(memo.toPlainText() == "国語の最新指示", "paste displays shared memo");
    button("clearCellButton").click();
    check(!memo.isEnabled(), "cell deletion disables memo");
    button("undoButton").click();
    check(memo.toPlainText() == "国語の最新指示", "cell deletion does not clear shared memo");

    auto &list = widget<QListView>(window, "studentListView");
    list.setCurrentIndex(list.model()->index(0, 0));
    emit list.clicked(list.currentIndex());
    check(widget<QLineEdit>(window, "studentNameInput").text() == "A", "student editor loaded");
    auto &materials = widget<QTextEdit>(window, "studentSubjectsTextEdit");
    materials.setPlainText("数学: 新教材\n国語: 教材更新\n国語: 重複教材\n英語:");
    memo.setPlainText("教材編集より新しい指示");
    button("applyCellButton").click();
    button("studentApplyButton").click();
    subjects = studentSubjects(studentsPath);
    check(subjects.at(0).toObject().value("lessonMemo").toString() == "数学の更新", "reordering preserves math memo");
    check(subjects.at(1).toObject().value("lessonMemo").toString() == "教材編集より新しい指示", "student editor preserves latest memo");
    check(subjects.at(2).toObject().value("lessonMemo").toString() == "重複側", "duplicate memos preserved in occurrence order");
    materials.setPlainText("数学: 新教材\n理科: 新規\n英語:");
    button("studentApplyButton").click();
    check(!memo.isEnabled() && subject.currentText() == "国語", "removed subject remains visible in schedule and disables memo");
    const auto renamedSubject = studentSubjects(studentsPath).at(1).toObject();
    check(renamedSubject.value("subjectName").toString() == "理科" && renamedSubject.value("lessonMemo").toString().isEmpty(), "renamed subject does not inherit old memo");
    materials.setPlainText("数学: 新教材\n理科: 新規\n英語:\n国語: 再登録");
    button("studentApplyButton").click();
    check(memo.isEnabled() && memo.toPlainText().isEmpty(), "new and reregistered subjects start empty");

    const QByteArray registered = read(studentsPath);
    put(studentsPath, registered + "\n");
    memo.setPlainText("保存を再試行する指示");
    answerDialog(QMessageBox::Ok);
    subject.setCurrentText("数学");
    check(subject.currentText() == "国語" && memo.toPlainText() == "保存を再試行する指示", "failed save restores combo without losing input");
    answerDialog(QMessageBox::Ok);
    table.setCurrentCell(0, 1);
    check(table.currentColumn() == 2 && memo.toPlainText() == "保存を再試行する指示", "failed save restores previous cell");
    check(read(studentsPath) == registered + "\n", "failed save preserves external data");
    put(studentsPath, registered);
    button("applyCellButton").click();
    button("saveScheduleButton").click();
    const QByteArray savedWeek = read(weekPath);
    check(QJsonDocument::fromJson(savedWeek).object().value("version") == 5 && !savedWeek.contains("\"memo\""), "weekly save writes v5 without memo");
    memo.setPlainText("翌週で確認する指示");
    button("applyCellButton").click();
    check(read(weekPath) == savedWeek, "memo-only save leaves the saved timetable unchanged");
    check(read(nextWeekPath) == oldSchedule("2026-09-14"), "future schedule need not be rewritten to share memo");
    button("nextWeekButton").click();
    check(memo.toPlainText() == "翌週で確認する指示", "existing future lesson displays the updated memo");
    memo.clear();
    button("applyCellButton").click();
    const auto emptyMemo = studentSubjects(studentsPath).last().toObject().value("lessonMemo");
    check(emptyMemo.isString() && emptyMemo.toString().isEmpty(), "empty memo explicitly saved");

    table.setCurrentCell(1, 0);
    grade.setCurrentText("中1");
    name.setCurrentText("A");
    subject.setCurrentText("数学");
    check(memo.toPlainText() == "数学の更新", "new lesson shows the shared memo before applying");
    button("applyCellButton").click();

    const QByteArray beforeCopy = read(studentsPath);
    answerDialog(QMessageBox::Yes);
    button("copyToThisWeek").click();
    const QString copiedWeek = QFileInfo(nextWeekPath).dir().filePath("2026-09-21.schedule");
    check(QJsonDocument::fromJson(read(copiedWeek)).object().value("version") == 5, "week copy writes the new schedule format");
    check(read(studentsPath) == beforeCopy, "week copy leaves shared memos unchanged");
}

int runIsolated()
{
    const QString base = QCoreApplication::applicationDirPath();
    const QStringList entries = QDir(base).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    check(entries == QStringList{QFileInfo(QCoreApplication::applicationFilePath()).fileName()},
          "fixtures require an empty folder with only the test executable");

    const QString studentsPath = base + "/data/students.json";
    const QString weekPath = base + "/schedules/2026-09-07.schedule";
    const QString nextWeekPath = base + "/schedules/2026-09-14.schedule";
    put(base + "/data/master.json", R"({"scheduleEditConfirmOnUnlock":0,"scheduleEditConfirmOnHistoryClear":0})");
    const QByteArray original = R"({"version":2,"gradeStudents":[
        {"grade":"中1","students":[{"name":"A","grade":7,"gender":0,"memo":"生徒全体","subjects":[
            {"name":"国語","materials":["旧教材"]},{"subjectName":"数学","lessonMemo":"数学の指示"},
            {"subjectName":"国語","lessonMemo":"重複側"},"英語"]},{"name":"B","grade":7,"gender":0}]},
        {"grade":"中2","students":[{"name":"C","grade":8,"gender":0,"subjects":[
            {"subjectName":"数学","lessonMemo":"Cの指示"}]}]}]})";
    put(studentsPath, original);
    put(weekPath, oldSchedule("2026-09-07"));
    put(nextWeekPath, oldSchedule("2026-09-14"));

    exerciseMemoEditor(studentsPath, weekPath, nextWeekPath);
    MainWindow reopened(weekPath);
    auto &memo = widget<QTextEdit>(reopened, "student1MemoTextEdit");
    check(memo.isEnabled() && memo.toPlainText().isEmpty(), "cleared memo stays empty after restart and v5 reload");
    check(read(nextWeekPath) == oldSchedule("2026-09-14"), "reading future schedule leaves old file unchanged");

    const QString legacyPath = base + "/schedules/2026-08-31.schedule";
    const QByteArray legacy = R"({"version":1,"monday":"2026-08-31","days":["月"],"periods":["1限目"],
        "schedule":[[{"teacherName":"T","lessons":[{"student1Name":"A","student1Grade":"中1","student1Subject":"国語","student1Memo":"旧1",
        "student2Name":"A","student2Grade":"中1","student2Subject":"数学","student2Memo":"旧2"}]}]]})";
    put(legacyPath, legacy);
    MainWindow legacyWindow(legacyPath);
    auto &legacyMemo = widget<QTextEdit>(legacyWindow, "student1MemoTextEdit");
    check(legacyMemo.isEnabled() && legacyMemo.toPlainText().isEmpty(), "v1 first slot ignores its old memo");
    widget<QTableWidget>(legacyWindow, "scheduleTable").setCurrentCell(1, 0);
    check(legacyMemo.toPlainText() == "数学の更新", "v1 second slot retains its subject and shows the shared memo");
    check(read(legacyPath) == legacy, "v1 read leaves original file unchanged");
    return 0;
}
}

int main(int argc, char **argv)
{
    QApplication application(argc, argv);
    if (application.arguments().contains("--isolated")) return runIsolated();

    // アプリは実行ファイルの隣へ保存するため、テスト用の実行ファイルだけを一時フォルダーへ置く。
    QTemporaryDir directory;
    check(directory.isValid(), "temporary directory");
    const QString executable = application.applicationFilePath();
    const QString isolated = directory.filePath(QFileInfo(executable).fileName());
    check(QFile::copy(executable, isolated), "copy isolated test executable");
    return QProcess::execute(isolated, {"--isolated"});
}
