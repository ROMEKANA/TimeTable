#include "mainwindow.h"
#include "localLaunch.h"
#include "sharedSession.h"

#include <QAction>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateEdit>
#include <QDir>
#include <QDirIterator>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QInputDialog>
#include <QInputMethodEvent>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPdfWriter>
#include <QPrintPreviewWidget>
#include <QPrinter>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextFragment>
#include <QTextEdit>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVersionNumber>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QWheelEvent>

#include <cstdio>
#include <cstdlib>

// 保存結果の解釈は、選択やイベントが発生する前に検証できる。
static_assert(EditorSave::actionFor(EditorSave::Result::Unchanged) == EditorSave::Action::Continue);
static_assert(EditorSave::actionFor(EditorSave::Result::Saved) == EditorSave::Action::Continue);
static_assert(EditorSave::actionFor(EditorSave::Result::InvalidInput) == EditorSave::Action::HoldDraft);
static_assert(EditorSave::actionFor(EditorSave::Result::Error) == EditorSave::Action::Abort);

// GUIの待ち時間を使わず、製品と同じタイマー判定に時刻を渡す。
struct EditModeTest
{
    static void checkAt(MainWindow &window, qint64 elapsed)
    {
        window.checkEditIdle(window.editIdleLastActivity + elapsed);
    }

    static void age(MainWindow &window, qint64 elapsed) { window.editIdleLastActivity -= elapsed; }
    static qint64 lastActivity(const MainWindow &window) { return window.editIdleLastActivity; }
    static bool tracking(const MainWindow &window) { return window.editIdleTimer->isActive(); }
    static bool locked(const MainWindow &window) { return window.scheduleEditLocked; }
};

struct LocalLaunchTest
{
    static QString path(const MainWindow &window) { return window.currentSchedulePath(); }
    static QString week(const MainWindow &window) { return window.currentWeek.monday.toString(Qt::ISODate); }
    static QByteArray canonical(const MainWindow &window) { return window.scheduleToJson().toUtf8(); }
    static void makeHistory(MainWindow &window)
    {
        window.history.append({ScheduleSnapshot(window.currentWeek)});
        window.historyIndex = 0;
        window.scheduleEditConfirmOnHistoryClear = 1;
    }
    static bool hasHistory(const MainWindow &window) { return !window.history.isEmpty(); }
    static void holdInput(MainWindow &window) { window.heldScheduleInput = true; }
    static bool hasHeldInput(const MainWindow &window) { return window.heldScheduleInput; }
    static QString lastFolder(const MainWindow &window)
    {
        return window.localSettings.value("lastScheduleOpenDirectory").toString();
    }
};

// 選択ダイアログに依存せず、帳票が使う集計とPDF保存を組み合わせて確かめる。
struct ReportOutputTest
{
    static auto salaryDefaults(const MainWindow &window, const QDate &month)
    {
        return window.salaryDailyPayDefaults("T1", month);
    }

    static bool salaryPdf(MainWindow &window, const QDate &month,
                          const QVector<TeacherDailyPayData> &daily, const QString &target)
    {
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Portrait, QMarginsF(8, 8, 8, 8)));
        return window.renderPdfToFile(&printer, target, [&](QPrinter *output)
        {
            window.renderSalaryStatementForPrint(output, "T1", month, {120, -10}, daily);
            return true;
        });
    }

    static void renderReports(MainWindow &window, const QString &base)
    {
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Portrait, QMarginsF(8, 8, 8, 8)));
        printer.setOutputFileName(base + "/daily.pdf");
        window.renderTeacherDailyReportForPrint(&printer, "T1", QDate(2026, 9, 7));
        printer.setOutputFileName(base + "/daily-empty.pdf");
        window.renderTeacherDailyReportForPrint(&printer, "未登録講師", QDate(2026, 9, 7));
        printer.setOutputFileName(base + "/guidance.pdf");
        window.renderGuidanceReportFormatForPrint(&printer, "中1", "A", "国語",
            {"教材 確認欄", QString(48, QChar(u'長'))});
        printer.setOutputFileName(base + "/guidance-empty.pdf");
        window.renderGuidanceReportFormatForPrint(&printer, {}, {}, {}, {});
    }
};

namespace
{
void check(bool passed, const char *message)
{
    if (passed) return;
    std::fprintf(stderr, "TimeTable window test: %s\n", message);
    std::exit(1);
}

template<typename T>
T &widget(QWidget &window, const char *name)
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

}

#include "scheduleOperationsTests.h"

namespace
{
QJsonArray studentSubjects(const QString &path)
{
    const auto groups = QJsonDocument::fromJson(read(path)).object().value("gradeStudents").toArray();
    const auto student = groups.at(0).toObject().value("students").toArray().at(0).toObject();
    check(student.value("name").toString() == "A", "student A fixture");
    return student.value("subjects").toArray();
}

void exerciseEditMode(const QString &base, const QString &studentsPath, const QString &weekPath)
{
    constexpr qint64 minute = 60'000;
    const QString teachersPath = base + "/data/teachers.json";
    const QString masterPath = base + "/data/master.json";
    const QByteArray teachersBefore = R"({"version":2,"teachers":[{"name":"T1","oneOnTwoRate":1800},{"name":"T2"}]})";
    const QByteArray studentsBefore = read(studentsPath);
    const QByteArray scheduleBefore = read(weekPath);
    const LocalData local(base, base + "/local");
    put(teachersPath, teachersBefore);

    MainWindow window(weekPath, nullptr, base + "/local");
    auto &mode = widget<QPushButton>(window, "scheduleEditModeButton");
    auto &table = widget<QTableWidget>(window, "scheduleTable");
    auto &subject = widget<QComboBox>(window, "student1SubjectComboBox");
    auto &studentList = widget<QListView>(window, "studentListView");
    auto &studentName = widget<QLineEdit>(window, "studentNameInput");
    auto &studentMemo = widget<QTextEdit>(window, "studentMemoTextEdit");
    auto &studentSubjectsEdit = widget<QTextEdit>(window, "studentSubjectsTextEdit");
    auto &teacherList = widget<QListView>(window, "teacherListView");
    auto &teacherName = widget<QLineEdit>(window, "teacherNameInput");
    auto &teacherMemo = widget<QTextEdit>(window, "teacherMemoTextEdit");
    auto &pay = widget<QSpinBox>(window, "teacherOneOnTwoRateSpinBox");
    const auto select = [](QListView &view, int row)
    {
        const auto index = view.model()->index(row, 0);
        view.setCurrentIndex(index);
        emit view.clicked(index);
    };
    auto guard = QTimer{};
    const char *phase = "idle and IME";
    QObject::connect(&guard, &QTimer::timeout, [&phase]()
    {
        if (const auto *dialog = QApplication::activeModalWidget())
            check(false, qPrintable(QString("unexpected dialog during %1: %2").arg(phase, dialog->windowTitle())));
    });
    guard.start(1500);

    check(EditModeTest::locked(window) && !EditModeTest::tracking(window), "view mode starts with timer stopped");
    mode.click();
    check(EditModeTest::tracking(window), "missing local settings default to enabled");
    EditModeTest::checkAt(window, 5 * minute - 1);
    check(!EditModeTest::locked(window), "five-minute boundary");

    EditModeTest::age(window, 2 * minute);
    const auto beforeMove = EditModeTest::lastActivity(window);
    QMouseEvent move(QEvent::MouseMove, QPointF(1, 1), QPointF(1, 1),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(table.viewport(), &move);
    check(EditModeTest::lastActivity(window) == beforeMove, "mouse hover leaves elapsed time alone");
    QWidget otherWindow;
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Shift, Qt::ShiftModifier);
    QApplication::sendEvent(&otherWindow, &key);
    check(EditModeTest::lastActivity(window) == beforeMove, "input outside the window does not restart timer");
    QApplication::sendEvent(&studentName, &key);
    check(EditModeTest::lastActivity(window) > beforeMove, "key input restarts timer");

    QInputMethodEvent preedit("変換中", {});
    QApplication::sendEvent(&studentName, &preedit);
    EditModeTest::checkAt(window, 5 * minute);
    check(!EditModeTest::locked(window), "IME composition defers timer lock");
    QInputMethodEvent endComposition;
    QApplication::sendEvent(&studentName, &endComposition);
    QDialog modal(&window);
    modal.setModal(true);
    modal.show();
    EditModeTest::checkAt(window, 5 * minute);
    check(!EditModeTest::locked(window), "modal dialog defers timer lock");
    modal.hide();
    window.setWindowState(Qt::WindowMinimized);
    EditModeTest::checkAt(window, 35 * minute);
    check(EditModeTest::locked(window) && !EditModeTest::tracking(window), "minimized window locks after elapsed-time jump");
    window.setWindowState(Qt::WindowNoState);
    check(read(weekPath) == scheduleBefore && read(studentsPath) == studentsBefore && read(teachersPath) == teachersBefore,
          "clean transition leaves old files byte-for-byte");

    mode.click();
    phase = "manual save";
    select(studentList, 0);
    select(teacherList, 0);
    studentMemo.setPlainText("正常な生徒編集");
    teacherMemo.setPlainText("正常な講師編集");
    subject.setCurrentText("数学");
    mode.click();
    phase = "invalid drafts";
    check(EditModeTest::locked(window) && table.currentRow() == 0 && table.currentColumn() == 0 &&
          studentList.currentIndex().row() == 0 && teacherList.currentIndex().row() == 0, "manual save keeps selections");
    check(read(studentsPath).contains("正常な生徒編集") && read(teachersPath).contains("正常な講師編集") &&
          read(weekPath) != scheduleBefore, "manual switch saves all valid changes");

    mode.click();
    studentName.clear();
    studentMemo.setPlainText("保持する生徒メモ");
    studentSubjectsEdit.setPlainText("保持中の教科:");
    teacherName.setText("T2");
    pay.setValue(2500);
    subject.setCurrentIndex(0);
    const QByteArray validStudents = read(studentsPath);
    const QByteArray validTeachers = read(teachersPath);
    const QByteArray validSchedule = read(weekPath);
    EditModeTest::checkAt(window, 5 * minute);
    check(EditModeTest::locked(window) && read(studentsPath) == validStudents &&
          read(teachersPath) == validTeachers && read(weekPath) == validSchedule, "three invalid drafts are held silently");
    check(!studentName.isEnabled() && studentName.text().isEmpty() && studentMemo.toPlainText() == "正常な生徒編集" &&
          !pay.isEnabled() && pay.findChild<QLineEdit *>()->echoMode() == QLineEdit::Password,
          "draft fields stay restricted and teacher pay stays masked");

    auto &lessonMemo = widget<QTextEdit>(window, "student1MemoTextEdit");
    phase = "permitted view edits";
    check(lessonMemo.isEnabled(), "registered lesson memo is available while schedule input is held");
    lessonMemo.setPlainText("閲覧中の授業メモ");
    widget<QPushButton>(window, "applyCellButton").click();
    studentMemo.setPlainText("閲覧中の生徒メモ");
    studentSubjectsEdit.setPlainText("国語: 新教材\n数学:\n国語:\n英語:");
    widget<QPushButton>(window, "studentApplyButton").click();
    const auto viewSaved = read(studentsPath);
    check(viewSaved.contains("閲覧中の生徒メモ") && viewSaved.contains("閲覧中の授業メモ") &&
          viewSaved.contains("新教材") && !viewSaved.contains("保持中の教科"), "view saves permitted changes only");

    phase = "cancel student selection";
    answerDialog(QMessageBox::Cancel);
    select(studentList, 1);
    check(studentList.currentIndex().row() == 0 && studentName.text().isEmpty(), "student discard cancellation restores selection");
    phase = "cancel teacher selection";
    answerDialog(QMessageBox::Cancel);
    select(teacherList, 1);
    check(teacherList.currentIndex().row() == 0 && teacherName.text() == "T2", "teacher discard cancellation restores selection");
    phase = "cancel cell selection";
    answerDialog(QMessageBox::Cancel);
    table.setCurrentCell(0, 1);
    check(table.currentColumn() == 0 && subject.currentText().isEmpty(), "cell discard cancellation restores selection");
    phase = "cancel week change";
    answerDialog(QMessageBox::Cancel);
    widget<QPushButton>(window, "nextWeekButton").click();
    check(table.horizontalHeaderItem(0)->text().contains("9/7"), "cancelling discard keeps the week");

    mode.click();
    phase = "resume and save conflict";
    check(studentName.text().isEmpty() && studentMemo.toPlainText() == "保持する生徒メモ" &&
          studentSubjectsEdit.toPlainText() == "保持中の教科:" && teacherName.text() == "T2" &&
          pay.value() == 2500 && subject.currentText().isEmpty(), "editing resumes exact held values");
    teacherName.setText("T1");
    subject.setCurrentText("国語");
    put(weekPath, scheduleBefore);
    answerDialog(QMessageBox::Ok);
    EditModeTest::checkAt(window, 5 * minute);
    check(!EditModeTest::locked(window) && !EditModeTest::tracking(window) &&
          read(weekPath) == scheduleBefore && read(teachersPath) != validTeachers && read(studentsPath) == viewSaved,
          "save conflict preserves disk and edit mode, with already saved teacher changes retained");
    EditModeTest::checkAt(window, 60 * minute);
    check(!EditModeTest::tracking(window), "idle retries are suspended after an error");
    put(weekPath, validSchedule);
    QApplication::sendEvent(&studentName, &key);
    check(EditModeTest::tracking(window), "next deliberate input restarts auto-lock after error");
    EditModeTest::checkAt(window, 5 * minute);
    check(EditModeTest::locked(window) && read(weekPath) != validSchedule &&
          studentName.text().isEmpty(), "retry saves valid schedule while invalid student remains held");
    answerDialog(QMessageBox::Discard);
    select(studentList, 1);
    check(studentList.currentIndex().row() == 1 && studentName.text() == "B", "discard changes only the selected student's editor");

    auto &settings = widget<QAction>(window, "actionSettings");
    phase = "settings";
    mode.click();
    EditModeTest::age(window, 4 * minute);
    const auto beforeSettings = EditModeTest::lastActivity(window);
    QTimer::singleShot(0, []()
    {
        auto &dialog = *QApplication::activeModalWidget();
        auto &enabled = widget<QCheckBox>(dialog, "scheduleEditAutoLockCheckBox");
        auto &minutes = widget<QComboBox>(dialog, "scheduleEditAutoLockMinutesComboBox");
        check(enabled.isChecked() && minutes.count() == 6 && minutes.currentData().toInt() == 5, "old settings use defaults");
        enabled.setChecked(false);
        check(!minutes.isEnabled(), "disabled auto-lock disables time choice");
        minutes.setCurrentIndex(minutes.findData(1));
        widget<QDialogButtonBox>(dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
    });
    settings.trigger();
    EditModeTest::checkAt(window, 35 * minute);
    check(!EditModeTest::locked(window) && !EditModeTest::tracking(window), "saving disabled setting stops timer");
    check(read(local.filePath("localSettings.json")).contains("scheduleEditAutoLockMinutes") &&
          !read(masterPath).contains("scheduleEditAutoLock"), "idle settings are local only");
    mode.click();
    check(EditModeTest::locked(window), "manual locking still works with auto-lock disabled");
    MainWindow reopened(weekPath, nullptr, base + "/local");
    widget<QPushButton>(reopened, "scheduleEditModeButton").click();
    check(!EditModeTest::tracking(reopened), "disabled setting survives restart");
    QTimer::singleShot(0, []()
    {
        auto &dialog = *QApplication::activeModalWidget();
        auto &enabled = widget<QCheckBox>(dialog, "scheduleEditAutoLockCheckBox");
        auto &minutes = widget<QComboBox>(dialog, "scheduleEditAutoLockMinutesComboBox");
        check(!enabled.isChecked() && !minutes.isEnabled() && minutes.currentData().toInt() == 1, "stored time survives restart");
        enabled.setChecked(true);
        widget<QDialogButtonBox>(dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
    });
    widget<QAction>(reopened, "actionSettings").trigger();
    check(EditModeTest::tracking(reopened) && EditModeTest::lastActivity(reopened) > beforeSettings,
          "re-enabling starts elapsed time from the settings save");
    EditModeTest::checkAt(reopened, minute - 1);
    check(!EditModeTest::locked(reopened), "shortened boundary is applied");
    EditModeTest::checkAt(reopened, minute);
    check(EditModeTest::locked(reopened), "one minute triggers automatic transition");

    phase = "new student and teacher drafts";
    auto &reopenedMode = widget<QPushButton>(reopened, "scheduleEditModeButton");
    reopenedMode.click();
    auto &newStudentName = widget<QLineEdit>(reopened, "studentNameInput");
    auto &newStudentGrade = widget<QComboBox>(reopened, "studentGradeComboBox");
    auto &newTeacherName = widget<QLineEdit>(reopened, "teacherNameInput");
    newStudentName.setText("新規生徒");
    newTeacherName.setText("新規講師");
    const auto beforeRegistration = read(studentsPath);
    EditModeTest::checkAt(reopened, minute);
    check(EditModeTest::locked(reopened) && read(studentsPath) == beforeRegistration &&
          read(teachersPath).contains("新規講師") && newStudentName.text() == "新規生徒",
          "valid teacher is registered alongside incomplete new student");
    answerDialog(QMessageBox::Cancel);
    check(!reopened.close() && newStudentName.text() == "新規生徒", "cancelling close preserves new draft");

    reopenedMode.click();
    newStudentGrade.setCurrentText("中1");
    reopenedMode.click();
    check(EditModeTest::locked(reopened) && read(studentsPath).contains("新規生徒"),
          "fixing new student draft and locking manually registers it");
}

void exerciseMemoEditor(const QString &studentsPath, const QString &weekPath, const QString &nextWeekPath)
{
    MainWindow window(weekPath, nullptr, QCoreApplication::applicationDirPath() + "/local");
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

// 通知文と送信済みの更新を、一覧・セル操作・週保存の入口から確認する。
void exerciseStudentScheduleSending(const QString &weekPath, const QString &nextWeekPath)
{
    const QString local = QCoreApplication::applicationDirPath() + "/local";
    const auto sent = [&weekPath]()
    {
        const auto root = QJsonDocument::fromJson(read(weekPath)).object();
        return StudentSchedule::SentStudents::fromJson(root.value("sentStudents").toObject());
    };
    {
        MainWindow window(weekPath, nullptr, local);
        auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
        auto &list = widget<QListView>(window, "studentScheduleListView");
        tabs.setCurrentWidget(&widget<QWidget>(window, "studentScheduleTab"));
        list.selectionModel()->select(list.model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
        const QString text = widget<QTextEdit>(window, "studentScheduleTabOutputTextEdit").toPlainText();
        check(text.contains("09/07 月曜日 1限目 国語\n09/08 火曜日 1限目 国語"),
              "recipient A sees ordered notification lines");
        list.selectionModel()->select(list.model()->index(1, 0), QItemSelectionModel::Select);
        widget<QPushButton>(window, "studentScheduleSentButton").click();
        widget<QPushButton>(window, "scheduleEditModeButton").click();
        widget<QPushButton>(window, "saveScheduleButton").click();
        check(sent().contains("中1", "A") && sent().contains("中1", "B"), "both recipients saved");
    }
    MainWindow window(weekPath, nullptr, local);
    const auto button = [&window](const char *id) -> QPushButton & { return widget<QPushButton>(window, id); };
    auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
    const int firstTab = tabs.currentIndex();
    tabs.setCurrentWidget(&widget<QWidget>(window, "studentScheduleTab"));
    auto &list = widget<QListView>(window, "studentScheduleListView");
    check(list.model()->index(0, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked, "reloaded sent status");
    tabs.setCurrentIndex(firstTab);
    button("scheduleEditModeButton").click();

    auto &table = widget<QTableWidget>(window, "scheduleTable");
    table.setCurrentCell(0, 0);
    button("cutCellButton").click();
    table.setCurrentCell(1, 1);
    button("pasteCellButton").click();
    button("saveScheduleButton").click();
    check(sent().contains("中1", "A") && sent().contains("中1", "B"), "same time cut/paste keeps both statuses");

    widget<QComboBox>(window, "student1SubjectComboBox").setCurrentText("数学");
    button("applyCellButton").click();
    button("saveScheduleButton").click();
    check(!sent().contains("中1", "A") && sent().contains("中1", "B"), "changed subject clears only A");
    button("undoButton").click();
    button("redoButton").click();
    button("saveScheduleButton").click();
    check(!sent().contains("中1", "A") && sent().contains("中1", "B"), "undo and redo do not restore sent status");

    table.setCurrentCell(0, 1);
    button("cutCellButton").click();
    button("saveScheduleButton").click();
    table.setCurrentCell(0, 0);
    button("pasteCellButton").click();
    button("saveScheduleButton").click();
    check(sent().students().isEmpty(), "save between cut and paste ends sent restoration");
    tabs.setCurrentWidget(&widget<QWidget>(window, "studentScheduleTab"));
    list.selectionModel()->select(list.model()->index(0, 0), QItemSelectionModel::ClearAndSelect);
    button("studentScheduleSentButton").click();
    tabs.setCurrentIndex(firstTab);
    button("saveScheduleButton").click();
    answerDialog(QMessageBox::Yes);
    button("copyToThisWeek").click();
    check(sent().contains("中1", "A"), "week copy keeps source status");
    check(!QJsonDocument::fromJson(read(nextWeekPath)).object().contains("sentStudents"),
          "week copy omits sent status from destination");
}

// 月初の並び、同名講師の列、日別調整と読込失敗を実データなしで比較する。
void exerciseSalary(const QString &base, const QString &weekPath)
{
    put(base + "/data/master.json", R"({"salaryTransportPay":400})");
    const QString priorWeek = base + "/schedules/2026-08-31.schedule";
    const auto lesson = [](const QString &name, const QString &grade, const QString &subject)
    {
        return QJsonObject{{"studentName", name}, {"studentGrade", grade}, {"subject", subject}};
    };
    const auto column = [](const QString &teacher, const QJsonArray &students)
    {
        return QJsonObject{{"teacherName", teacher}, {"lessons", QJsonArray{QJsonValue(students)}}};
    };
    const auto week = [](const char *monday, const QJsonArray &days, const QJsonArray &columns)
    {
        return QJsonDocument(QJsonObject{{"version", 5}, {"monday", monday}, {"days", days},
            {"periods", QJsonArray{"1限目"}}, {"schedule", columns}}).toJson(QJsonDocument::Compact);
    };
    const auto math = lesson("A", "高1", "数学");
    const auto english = lesson("B", "中1", "英語");
    const auto single = column("T1", {english});
    put(priorWeek, week("2026-08-31", {"月", "火"}, {QJsonArray{single}, QJsonArray{single}}));
    put(base + "/schedules/2026-09-14.schedule", week("2026-09-14", {"月"},
        {QJsonValue(QJsonArray{column("Other", {english})})}));
    put(weekPath, week("2026-09-07", {"月"}, {QJsonValue(QJsonArray{
        column("T1", {math, english}), single, column("Other", {lesson("C", "中1", "")})})}));
    check(DataIntegrity::validDocument(read(weekPath), "schedule"), "salary fixture week is valid");
    check(DataIntegrity::validDocument(read(priorWeek), "schedule"), "salary fixture cross-month week is valid");

    QTimer warningsTimer;
    int warnings = 0;
    bool expectWarnings = false;
    QObject::connect(&warningsTimer, &QTimer::timeout, [&]()
    {
        auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!dialog) return;
        check(expectWarnings && dialog->button(QMessageBox::Ok),
              qPrintable("unexpected salary dialog: " + dialog->windowTitle() + " " + dialog->text()));
        ++warnings;
        dialog->button(QMessageBox::Ok)->click();
    });
    warningsTimer.start(10);
    MainWindow window(weekPath, nullptr, base + "/local");
    const QDate month(2026, 9, 1);
    auto daily = ReportOutputTest::salaryDefaults(window, month);
    check(daily.size() == 30 && daily.at(0).lessonCount == 1 && daily.at(0).transportPay == 400,
          "salary defaults include the September part of a cross-month week");
    check(daily.at(6).lessonCount == 2 && daily.at(6).highSchoolStudentCount == 1 &&
          daily.at(6).transportPay == 400 && daily.at(7).transportPay == 0,
          "separate teacher columns, high school allowance and workday transport");
    daily[6].highSchoolStudentCount = 2;
    daily[6].businessPay = 300;
    daily[6].transportPay = 111;

    const QString path = base + "/salary.pdf";
    check(ReportOutputTest::salaryPdf(window, month, daily, path), "salary PDF saved");
    QPdfDocument pdf;
    check(pdf.load(path) == QPdfDocument::Error::None && pdf.pageCount() == 1, "salary renders one page");
    const QString contents = pdf.getAllText(0).text();
    check(contents.contains("1,400") && contents.contains("4,411") &&
          contents.contains("5,811") && contents.contains("5,691"),
          qPrintable("daily subtotals, gross pay and post-deduction pay: " + contents));
    pdf.close();

    const QByteArray savedPdf = read(path);
    put(priorWeek, "broken JSON");
    expectWarnings = true;
    check(ReportOutputTest::salaryDefaults(window, month).isEmpty(), "corrupt week blocks salary defaults");
    check(!ReportOutputTest::salaryPdf(window, month, daily, path), "corrupt week blocks rendering");
    check(warnings > 0 && read(path) == savedPdf && read(priorWeek) == "broken JSON",
          "report failure preserves the existing PDF and corrupt source");
}

// 既存の帳票について改ページ・空の様式・保存形式を固定し、選択キャンセルを確認する。
void exerciseReportOutput(const QString &base, const QString &weekPath)
{
    put(base + "/data/master.json", R"({"teacherScheduleBlocksPerPage":1,"teacherScheduleIncludeEmptySlots":0})");
    QByteArray week = oldSchedule("2026-09-07");
    week.replace("\"T2\"", "\"T1\"");
    put(weekPath, week);
    MainWindow window(weekPath, nullptr, base + "/local");
    ReportOutputTest::renderReports(window, base);
    QPdfDocument pdf;
    const auto load = [&](const char *file, int pages)
    {
        pdf.close();
        check(pdf.load(base + "/" + file) == QPdfDocument::Error::None && pdf.pageCount() == pages &&
              pdf.pagePointSize(0) == QPageSize(QPageSize::A4).sizePoints(), file);
    };
    load("daily.pdf", 3);
    check(pdf.getAllText(0).text().contains("国語") && pdf.getAllText(0).text().contains("次回予定") &&
          pdf.getAllText(1).text().contains("数学") && pdf.getAllText(2).text().contains("その他業務"),
          "two blocks and the summary appear in order on separate pages");
    load("daily-empty.pdf", 1);
    check(pdf.getAllText(0).text().contains("見つかりませんでした"), "empty teacher daily report retains its message");
    load("guidance.pdf", 1);
    const auto populated = pdf.getAllText(0);
    check(populated.text().contains("指導報告書") && populated.text().contains("国語") &&
          populated.text().contains("教材 確認欄") && populated.boundingRectangle().height() > 300,
          "populated guidance cover and two blocks occupy the page");
    load("guidance-empty.pdf", 1);
    check(pdf.getAllText(0).text().contains("指導報告書") &&
          !pdf.getAllText(0).text().contains("教材 確認欄"), "blank report retains the form only");

    QApplication::clipboard()->setText("キャンセル前");
    for (const auto &[button, title] : QList<QPair<const char *, QString>>{
             {"outputStudentSchedule", "生徒予定表"}, {"outputStudentScheduleForDateRange", "期間指定の生徒予定表"},
             {"guidanceReportButton", "指導報告書"}})
    {
        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog && dialog->windowTitle() == title, "the expected report selection dialog opens");
            dialog->reject();
        });
        widget<QPushButton>(window, button).click();
        check(QApplication::clipboard()->text() == "キャンセル前", "cancel leaves clipboard text unchanged");
    }
}

// 旧形式の保存結果と、週切り替えを止める競合・容量超過を固定する。
void exerciseWeekStorage(const QString &base, const QString &weekPath, const QString &nextWeekPath)
{
    const QByteArray legacy = R"({"version":1,"monday":"2026-09-07","days":["月"],"periods":["1限目"],
        "schedule":[[{"teacherName":"T1","lessons":[{"student1Name":"A","student1Grade":"中1","student1Subject":"国語",
        "student2Name":"A","student2Grade":"中1","student2Subject":"数学","memo":"旧メモ"}]}]],
        "sentStudents":{"中1":["A"]}})";
    const QByteArray canonical = R"({"days":["月"],"monday":"2026-09-07","periods":["1限目"],"schedule":[[{"lessons":[[{"maxStudents":0,"studentGrade":"中1","studentName":"A","subject":"国語"},{"maxStudents":0,"studentGrade":"中1","studentName":"A","subject":"数学"}]],"teacherName":"T1"}]],"sentStudents":{"中1":["A"]},"version":5})";
    const QByteArray extraSlot = R"({"version":5,"monday":"2026-09-14","days":["火"],"periods":["1限目"],
        "schedule":[[{"teacherName":"T2","lessons":[[{"studentName":"","studentGrade":"","subject":""},
        {"studentName":"","studentGrade":"","subject":""},{"studentName":"B","studentGrade":"中1","subject":"数学"}]]}]]})";
    put(weekPath, legacy);
    put(nextWeekPath, extraSlot);
    MainWindow window(weekPath, nullptr, base + "/local");
    auto &table = widget<QTableWidget>(window, "scheduleTable");
    const auto button = [&window](const char *id) -> QPushButton & { return widget<QPushButton>(window, id); };
    check(read(weekPath) == legacy, "loading v1 leaves its original bytes intact");
    button("scheduleEditModeButton").click();
    button("saveScheduleButton").click();
    check(read(weekPath) == canonical, "saving v1 produces the established compact v5 bytes");

    const QByteArray external = canonical + "\n";
    put(weekPath, external);
    answerDialog(QMessageBox::Cancel);
    button("nextWeekButton").click();
    check(table.horizontalHeaderItem(0)->text().contains("9/7") && read(weekPath) == external,
          "cancel on textual change keeps the active week and external bytes");
    QTimer::singleShot(0, []()
    {
        auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        check(dialog && dialog->button(QMessageBox::Yes), "week switch offers to save");
        answerDialog(QMessageBox::Ok);
        dialog->button(QMessageBox::Yes)->click();
    });
    button("nextWeekButton").click();
    check(table.horizontalHeaderItem(0)->text().contains("9/7") && read(weekPath) == external,
          "save conflict also stops the switch");

    put(weekPath, canonical);
    answerDialog(QMessageBox::Ok);
    button("nextWeekButton").click();
    check(table.horizontalHeaderItem(0)->text().contains("9/7") && read(nextWeekPath) == extraSlot,
          "nonempty overflow is rejected without truncation or a partial week switch");
    QByteArray fits = extraSlot;
    fits.replace("\"studentName\":\"B\",\"studentGrade\":\"中1\",\"subject\":\"数学\"",
                 "\"studentName\":\"\",\"studentGrade\":\"\",\"subject\":\"\"");
    put(nextWeekPath, fits);
    button("nextWeekButton").click();
    check(table.horizontalHeaderItem(0)->text().contains("9/15") && table.rowCount() == 2 && read(nextWeekPath) == fits,
          "empty overflow keeps configured capacity and Tuesday keeps its actual calendar date");
}

// 別プロセスのクライアントを動かしながら、受信側のGUIイベントを処理する。
void exerciseLocalLaunch(const QString &base, const QString &weekPath, const QString &nextWeekPath)
{
    using Probe = LocalLaunchTest;
    const QString external = base + "/外部 ファイル/時間割.schedule";
    put(external, oldSchedule("2026-09-14"));
    MainWindow window(weekPath, nullptr, base + "/local");
    put(weekPath, Probe::canonical(window));
    window.show();
    auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
    tabs.setCurrentWidget(&widget<QWidget>(window, "studentTab"));

    LocalLaunch receiver(base);
    const bool listening = receiver.listen([&](const QString &path) { return window.enqueueExternalLaunch(path); });
    check(listening, qPrintable("start local launch server: " + receiver.errorString()));

    const auto client = [&](QProcess &process, const QString &root, const QString &path, int retryMs = 0)
    {
        process.start(QCoreApplication::applicationFilePath(), {"--launch-probe", root, path, QString::number(retryMs)});
    };
    const auto wait = [](QProcess &process, LocalLaunch::ForwardResult result)
    {
        QEventLoop loop;
        QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(6000, &loop, &QEventLoop::quit);
        if (process.state() != QProcess::NotRunning) loop.exec();
        check(process.state() == QProcess::NotRunning && process.exitStatus() == QProcess::NormalExit &&
            process.exitCode() == static_cast<int>(result),
            qPrintable(QString("launch client exit %1, expected %2").arg(process.exitCode()).arg(static_cast<int>(result))));
    };
    const auto drain = []
    {
        QEventLoop loop;
        QTimer::singleShot(160, &loop, &QEventLoop::quit);
        loop.exec();
    };

    QProcess first, second;
    window.setWindowState(Qt::WindowMaximized | Qt::WindowMinimized);
    client(first, base + "/.", {});
    wait(first, LocalLaunch::ForwardResult::Accepted);
    drain();
    check(!window.isMinimized() && window.isMaximized() && tabs.currentWidget()->objectName() == "studentTab",
          "activation restores the maximized window and keeps the current tab");

    QDialog modal(&window);
    modal.setModal(true);
    modal.show();
    client(first, base, external);
    client(second, base, {});
    wait(first, LocalLaunch::ForwardResult::Accepted);
    wait(second, LocalLaunch::ForwardResult::Accepted);
    drain();
    check(Probe::path(window) == weekPath && tabs.currentWidget()->objectName() == "studentTab",
          "requests acknowledged during a dialog wait without changing the view");
    modal.reject();
    drain();
    check(Probe::path(window) == external && Probe::week(window) == "2026-09-14" &&
          tabs.currentWidget()->objectName() == "scheduleTab" && Probe::lastFolder(window).isEmpty() &&
          EditModeTest::locked(window), "external load opens the schedule tab in view mode and leaves dialog history alone");

    const QString otherRoot = base + "/別配置";
    check(QDir().mkpath(otherRoot), "alternate app directory");
    client(first, otherRoot, weekPath);
    wait(first, LocalLaunch::ForwardResult::NoListener);
    check(Probe::path(window) == external, "another install does not forward to this window");

    LocalLaunch delayed(otherRoot);
    QStringList delayedRequests;
    client(first, otherRoot, external, 2000);
    QTimer::singleShot(150, [&] {
        check(delayed.listen([&](const QString &path) {
            delayedRequests.append(path);
            return false;
        }), "start delayed listener in other install");
    });
    wait(first, LocalLaunch::ForwardResult::Failed);
    check(delayedRequests == QStringList{external}, "a racing launch retries and reports a rejected request as failure");

    // 確認の順番とキャンセル時の状態を確認し、同じファイルも再読み込みする。
    const auto request = [&](const QString &path, QList<QMessageBox::StandardButton> answers)
    {
        QTimer respond;
        QObject::connect(&respond, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!dialog) return;
            check(!answers.isEmpty() && dialog->button(answers.first()), "unexpected launch confirmation");
            dialog->button(answers.takeFirst())->click();
        });
        respond.start(10);
        check(window.enqueueExternalLaunch(path), "queue file load for dialog test");
        drain();
        check(answers.isEmpty(), "expected launch confirmations were shown");
    };
    request(weekPath, {QMessageBox::Cancel});
    check(Probe::path(window) == external && read(external) == oldSchedule("2026-09-14"),
          "cancel preserves the edited view and the file");
    request(weekPath, {QMessageBox::Yes});
    check(Probe::path(window) == weekPath && read(external) != oldSchedule("2026-09-14"),
          "save writes the currently open file before switching");

    Probe::makeHistory(window);
    request(nextWeekPath, {QMessageBox::No});
    check(Probe::path(window) == weekPath && Probe::hasHistory(window), "history confirmation can cancel the load");
    request(weekPath, {QMessageBox::Yes});
    check(Probe::path(window) == weekPath && !Probe::hasHistory(window), "reopening the same file clears history");

    Probe::holdInput(window);
    request(nextWeekPath, {QMessageBox::Cancel});
    check(Probe::path(window) == weekPath && Probe::hasHeldInput(window), "cancel preserves held input");
    request(nextWeekPath, {QMessageBox::Discard});
    check(Probe::path(window) == nextWeekPath && !Probe::hasHeldInput(window), "confirmed load clears held input");

    const QString missing = base + "/2026-10-05.schedule";
    const QString invalid = base + "/invalid.schedule";
    put(invalid, "broken JSON");
    request(missing, {QMessageBox::No, QMessageBox::Ok});
    request(invalid, {QMessageBox::No, QMessageBox::Ok});
    check(Probe::path(window) == nextWeekPath && !QFile::exists(missing) && read(invalid) == "broken JSON",
          "missing and invalid files keep the current week and original files");

    const QString backup = base + "/backups/fixture/week.schedule";
    QByteArray backupBytes = oldSchedule("2026-09-07");
    backupBytes.replace("T1", "Restored");
    put(backup, backupBytes);
    request(backup, {QMessageBox::No});
    check(Probe::path(window) == weekPath && window.statusBar()->currentMessage().contains("復元"),
          "backup opening selects the normal week file as the restore target");
    widget<QPushButton>(window, "saveScheduleButton").click();
    check(read(weekPath).contains("Restored") && read(backup) == backupBytes &&
          read(nextWeekPath) == oldSchedule("2026-09-14"), "restore writes the normal week only and preserves unsaved sources");

    put(weekPath, read(weekPath) + "\n");
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        check(dialog && dialog->button(QMessageBox::Cancel), "close waits for save confirmation");
        client(first, base, external);
        wait(first, LocalLaunch::ForwardResult::Failed);
        dialog->button(QMessageBox::Cancel)->click();
    });
    check(!window.close() && window.isVisible(), "launch request does not interrupt a canceled close");
    client(first, base, {});
    wait(first, LocalLaunch::ForwardResult::Accepted);
    drain();
    check(Probe::path(window) == weekPath, "requests resume after close is canceled");
}

// 実画面を開かず、タブのクリックとホイールをQtの通常の入力経路へ送る。
void exerciseTabNavigation(const QString &base, const QString &weekPath)
{
    const QString legacyState = base + "/data/appState.json";
    const QString localRoot = base + "/local";
    put(legacyState, R"({"mainTabName":"exportTab","scheduleMonday":"2026-09-07"})");
    MainWindow window({}, nullptr, localRoot);
    window.resize(1500, 850);
    window.show();
    QApplication::processEvents();
    auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
    auto &bar = *tabs.tabBar();
    auto &table = widget<QTableWidget>(window, "scheduleTable");
    check(tabs.currentWidget()->objectName() == "exportTab", "startup restores named tab");
    const auto clickTab = [&bar](int index)
    {
        const QPoint point = bar.tabRect(index).center();
        QMouseEvent press(QEvent::MouseButtonPress, point, bar.mapToGlobal(point),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, bar.mapToGlobal(point),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&bar, &press);
        QApplication::sendEvent(&bar, &release);
        QApplication::processEvents();
    };

    for (int mode = 0; mode < 2; ++mode)
    {
        if (mode == 1) widget<QPushButton>(window, "scheduleEditModeButton").click();
        table.setCurrentCell(0, 0);
        for (int index = 0; index < tabs.count(); ++index)
        {
            clickTab(index);
            check(tabs.currentIndex() == index, "click keeps selected tab in each mode");
        }
        table.selectionModel()->clear();
        clickTab(1);
        check(tabs.currentIndex() == 1, "deferred cell deselection does not switch tabs");
    }

    put(legacyState, R"({"mainTabName":"scheduleTab"})");
    put(weekPath, oldSchedule("2026-09-07") + "\n");
    QApplication::processEvents();
    check(tabs.currentIndex() == 1, "external state and schedule replacement do not switch tabs");
    const QPoint point = bar.tabRect(1).center();
    QWheelEvent wheel(point, bar.mapToGlobal(point), {}, {0, 120}, Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&bar, &wheel);
    check(tabs.currentIndex() == 1, "wheel over main tab bar does not navigate");

    clickTab(0);
    table.setCurrentCell(0, 0);
    auto &memo = widget<QTextEdit>(window, "student1MemoTextEdit");
    memo.setPlainText("保存に失敗する入力");
    const QString studentsPath = base + "/data/students.json";
    const QByteArray students = read(studentsPath);
    put(studentsPath, students + "\n");
    answerDialog(QMessageBox::Ok);
    clickTab(1);
    check(tabs.currentIndex() == 1 && memo.toPlainText() == "保存に失敗する入力",
          "failed updateCell preserves tab choice and pending memo");
    check(read(studentsPath) == students + "\n", "failed updateCell preserves external change");

    clickTab(tabs.count() - 1);
    widget<QTextBrowser>(window, "manualBrowser").anchorClicked(QUrl("timetable://tab/0"));
    check(tabs.currentIndex() == 0, "explicit manual link still navigates");
    put(studentsPath, students);
    widget<QPushButton>(window, "applyCellButton").click();
    QKeyEvent nextTab(QEvent::KeyPress, Qt::Key_Tab, Qt::ControlModifier);
    QApplication::sendEvent(&tabs, &nextTab);
    check(tabs.currentIndex() == 1, "explicit keyboard tab navigation still works");
    put(legacyState, R"({"mainTabName":"exportTab"})");
    MainWindow opened(weekPath, nullptr, localRoot);
    check(widget<QTabWidget>(opened, "mainTabWidget").currentIndex() == 0,
          "explicit schedule file opens on schedule tab");
    const QByteArray log = read(LocalData(base, localRoot).filePath("logs/tabs.log"));
    check(log.contains("tab-bar wheel ignored") && log.contains("navigation manual-link") &&
          log.contains("student-schedule updateCell failed") &&
          log.contains("navigation startup-schedule-file"), "opt-in log records input, navigation and errors");
    check(!log.contains(studentsPath.toUtf8()) && !log.contains(memo.toPlainText().toUtf8()),
          "diagnostic log excludes filenames and memo text");
}

// 設定ダイアログを通常のメニューから開き、表示と保存先の振り分けを確かめる。
void editPdfDirectories(MainWindow &window, const QString &expectedOutput, const QString &expectedInput,
                        const QString &newOutput = {}, bool clearInput = false)
{
    QTimer::singleShot(0, [=]()
    {
        QWidget *dialog = QApplication::activeModalWidget();
        check(dialog != nullptr, "settings dialog opens");
        auto *output = dialog->findChild<QLineEdit *>("schedulePdfOutputDirLineEdit");
        auto *input = dialog->findChild<QLineEdit *>("guidanceReportPdfDirLineEdit");
        auto *buttons = dialog->findChild<QDialogButtonBox *>("buttonBox");
        check(output && input && buttons, "PDF settings controls");
        check(output->text() == expectedOutput && input->text() == expectedInput, "effective PDF settings");
        if (!newOutput.isNull()) output->setText(newOutput);
        if (clearInput) input->clear();
        auto *button = buttons->button(newOutput.isNull() && !clearInput ? QDialogButtonBox::Cancel : QDialogButtonBox::Save);
        check(button != nullptr, "settings button");
        button->click();
    });
    widget<QAction>(window, "actionSettings").trigger();
}

// 人工データで設定の入口、学校候補の即時保存、既存の給与設定を確かめる。
void exerciseSettings(const QString &base, const QString &weekPath)
{
    const QString data = base + "/data/";
    const QByteArray students = R"({"version":2,"gradeStudents":[{"grade":"中1","students":[
        {"name":"A","grade":7,"gender":0,"school":"削除対象校"}]}]})";
    const QByteArray schoolList = R"({"version":1,"schools":["削除対象校","既存校"]})";
    const QByteArray master = R"({"scheduleEditConfirmOnUnlock":0,
        "salaryOneOnTwoRate":2111,"salaryOneOnOneRate":1222,"salaryHighSchoolAllowance":333,"salaryTransportPay":444})";
    put(data + "students.json", students);
    put(data + "school.json", schoolList);
    put(data + "master.json", master);

    {
        MainWindow window(weekPath, nullptr, base + "/local");
        const QByteArray loadedMaster = read(data + "master.json");
        // 起動時の正規化を済ませた後の状態を、学校操作の前後で比較する。
        window.show();
        QApplication::processEvents();
        auto &bar = *window.menuBar();
        auto &action = widget<QAction>(window, "actionSettings");
        check(bar.actions().indexOf(&action) == 1 && action.menu() == nullptr, "settings occupies the former menu position");
        auto &studentList = widget<QListView>(window, "studentListView");
        studentList.setCurrentIndex(studentList.model()->index(0, 0));
        emit studentList.clicked(studentList.currentIndex());
        auto &combo = widget<QComboBox>(window, "studentSchoolComboBox");
        check(combo.currentText() == "削除対象校", "registered student starts with the school");

        QTimer::singleShot(0, [&]()
        {
            auto *dialog = QApplication::activeModalWidget();
            check(dialog && dialog->objectName() == "SettingsDialog", "menu click opens settings directly");
            auto &tabs = widget<QTabWidget>(*dialog, "settingsTabWidget");
            const QStringList labels{"基本データ", "時間割", "生徒予定出力", "生徒", "講師", "出力", "指導報告書", "マニュアル"};
            check(tabs.count() == labels.size() && tabs.currentIndex() == 0, "settings tab count and initial tab");
            for (int index = 0; index < labels.size(); ++index)
                check(tabs.tabText(index) == labels[index], "settings tabs match the main window order");
            tabs.setCurrentWidget(&widget<QWidget>(*dialog, "studentSettingsTab"));
            auto &list = widget<QListWidget>(*dialog, "schoolListWidget");
            auto &add = widget<QPushButton>(*dialog, "addSchoolButton");
            auto &remove = widget<QPushButton>(*dialog, "deleteSchoolButton");
            check(list.count() == 2 && list.item(0)->text() == "削除対象校" && !remove.isEnabled(), "initial school candidates and selection");

            const auto enterSchool = [&add](const QString &school, bool duplicate = false)
            {
                QTimer::singleShot(0, [school, duplicate]()
                {
                    auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
                    check(input != nullptr, "school name input opens");
                    input->setTextValue(school);
                    if (duplicate) answerDialog(QMessageBox::Ok);
                    input->accept();
                });
                add.click();
            };
            QTimer::singleShot(0, []()
            {
                auto *locked = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                check(locked && locked->windowTitle() == "閲覧モード", "school edit preserves the viewing-mode guard");
                locked->reject();
            });
            add.click();
            check(read(data + "school.json") == schoolList, "viewing mode cannot change the school file");
            QTimer::singleShot(0, []()
            {
                auto *locked = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                check(locked && locked->windowTitle() == "閲覧モード", "viewing mode offers edit mode");
                locked->accept();
            });
            add.click();
            enterSchool("   ");
            check(read(data + "school.json") == schoolList, "blank school leaves the file intact");
            enterSchool(" 追加校 ");
            check(list.findItems("追加校", Qt::MatchExactly).size() == 1 && combo.findText("追加校") >= 0, "addition immediately updates both lists");
            const auto afterAdd = read(data + "school.json");
            enterSchool("追加校", true);
            check(read(data + "school.json") == afterAdd && list.count() == 3, "duplicate school leaves the list and file intact");

            list.setCurrentItem(list.findItems("削除対象校", Qt::MatchExactly).first());
            answerDialog(QMessageBox::No);
            remove.click();
            check(list.count() == 3, "canceling deletion retains the school");
            answerDialog(QMessageBox::Yes);
            remove.click();
            check(list.count() == 2 && list.findItems("削除対象校", Qt::MatchExactly).isEmpty(), "deletion immediately updates the settings list");
            check(combo.findText("削除対象校") == -1 && combo.currentText() == "削除対象校", "removed choice disappears while the student's school is preserved");
            widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Cancel)->click();
        });
        const QPoint point = bar.actionGeometry(&action).center();
        QMouseEvent press(QEvent::MouseButtonPress, point, bar.mapToGlobal(point),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, bar.mapToGlobal(point),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&bar, &press);
        QApplication::sendEvent(&bar, &release);
        check(read(data + "students.json") == students, "school changes do not write student data");
        check(read(data + "master.json") == loadedMaster, "school changes do not write other settings");

        QTimer::singleShot(0, []()
        {
            auto *dialog = QApplication::activeModalWidget();
            check(dialog != nullptr, "legacy manual settings link opens");
            auto &tabs = widget<QTabWidget>(*dialog, "settingsTabWidget");
            check(tabs.currentWidget()->objectName() == "teacherSettingsTab", "legacy salary link opens teacher settings");
            auto &rate = widget<QSpinBox>(*dialog, "salaryOneOnTwoRateSpinBox");
            check(rate.value() == 2111, "teacher tab displays previously saved salary");
            rate.setValue(2222);
            widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
        });
        emit widget<QTextBrowser>(window, "manualBrowser").anchorClicked(QUrl("timetable://settings/4"));
    }

    MainWindow reopened(weekPath, nullptr, base + "/local");
    auto &combo = widget<QComboBox>(reopened, "studentSchoolComboBox");
    check(combo.findText("追加校") >= 0 && combo.findText("削除対象校") == -1, "school changes survive reopening from disk");
    const auto saved = QJsonDocument::fromJson(read(data + "master.json")).object();
    check(saved.value("salaryOneOnTwoRate").toInt() == 2222 && saved.value("salaryOneOnOneRate").toInt() == 1222 &&
          saved.value("salaryHighSchoolAllowance").toInt() == 333 && saved.value("salaryTransportPay").toInt() == 444,
          "salary saves using the existing settings keys");
}

// 本物の内蔵マニュアルを使い、目次順に全ページを表示してリンクを辿る。
void exerciseManual(const QString &base, const QString &weekPath)
{
    const QString master = base + "/data/master.json";
    put(master, R"({"manualFontFamily":"Arial","manualBodyFontSize":17,"manualTitleFontSize":27,"manualHeadingFontSize":19,"manualSubheadingFontSize":15,"manualHeadingColor":"#123456","manualTextColor":"#212223","manualImportantColor":"#b43244","manualLinkColor":"#003381","manualBackgroundColor":"#dedede","manualLineHeight":168,"manualMargin":24,"manualParagraphSpacing":13})");
    const QString external = base + "/data/manual.md";
    const QString oldDefault = base + "/defaults/manual.md";
    check(!QFile::exists(external) && !QFile::exists(oldDefault), "manual starts without external files");

    QVector<ManualPage> pages;
    QString error;
    check(loadManualPages(&pages, &error), qPrintable(error));
    const QStringList migratedIds{
        "teacher-flow", "teacher-memo", "teacher-output", "admin-start", "admin-master",
        "admin-schedule", "admin-student-schedule", "admin-output", "admin-guidance-pdf",
        "admin-data", "qa-edit-save", "qa-output", "qa-data", "quick-reference"
    };
    const QStringList tabNames{"scheduleTab", "studentTab", "teacherTab", "exportTab", "guidanceReportPdfTab", "manualTab"};
    const QStringList settingsNames{"basicDataTab", "scheduleSettingsTab", "scheduleOutputTab", "guidanceReportTab",
                                    "teacherSettingsTab", "manualSettingsTab", "studentScheduleSettingsTab", "studentSettingsTab"};
    QHash<QString, int> pageById;
    QSet<QString> resourcePaths;
    for (int i = 0; i < pages.size(); ++i)
    {
        check(!pageById.contains(pages[i].id), "manual page IDs are unique");
        pageById.insert(pages[i].id, i);
        resourcePaths.insert(':' + pages[i].resourceUrl.path());
    }
    int previous = -1;
    for (const QString &id : migratedIds)
    {
        check(pageById.value(id, -1) > previous, qPrintable("missing or reordered migrated ID: " + id));
        previous = pageById.value(id);
    }
    QDirIterator assets(":/manual", {"*.md"}, QDir::Files, QDirIterator::Subdirectories);
    while (assets.hasNext())
        check(resourcePaths.remove(assets.next()), "every embedded Markdown page is indexed");
    check(resourcePaths.isEmpty(), "all indexed Markdown pages are embedded");

    const QString localRoot = base + "/local";
    {
        MainWindow window(weekPath, nullptr, localRoot);
        auto &tree = widget<QTreeWidget>(window, "manualTopicTree");
        auto &browser = widget<QTextBrowser>(window, "manualBrowser");
        auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
        auto &results = widget<QLabel>(window, "manualResultLabel");
        auto &search = widget<QLineEdit>(window, "manualSearchEdit");
        auto &stack = widget<QStackedWidget>(window, "manualStackedWidget");
        check(browser.document()->begin().text() == pages.first().title, "built-in manual opens without external files");
        check(!QFile::exists(external), "manual is not copied to data");
        check(results.text() == QString("全%1件").arg(pages.size()), "manual initial result count");
        check(browser.palette().color(QPalette::Base) == QColor("#dedede"), "saved background is applied");

        QSet<QUrl> links;
        QVector<QTreeWidgetItem *> pageItems;
        for (int c = 0; c < tree.topLevelItemCount(); ++c)
        {
            const auto *category = tree.topLevelItem(c);
            for (int p = 0; p < category->childCount(); ++p)
            {
                auto *item = category->child(p);
                const int index = pageItems.size();
                check(index < pages.size() && category->text(0) == pages[index].category &&
                      item->text(0) == pages[index].title, "tree follows manual index order");
                pageItems.append(item);
                tree.setCurrentItem(item);
                auto *document = browser.document();
                check(document->begin().text() == pages[index].title &&
                      document->toPlainText().size() > pages[index].title.size(), "manual page renders title and body");
                check(document->baseUrl() == pages[index].resourceUrl, "manual image base points to the current resource");
                for (QTextBlock block = document->begin(); block.isValid(); block = block.next())
                {
                    for (auto it = block.begin(); !it.atEnd(); ++it)
                    {
                        const auto format = it.fragment().charFormat();
                        if (format.isAnchor()) links.insert(QUrl(format.anchorHref()));
                    }
                }
            }
        }
        check(pageItems.size() == pages.size(), "all manual pages are selectable");
        tree.setCurrentItem(pageItems[pageById.value("teacher-flow")]);
        auto *document = browser.document();
        const QTextBlock title = document->begin();
        const auto titleFormat = title.begin().fragment().charFormat();
        check(document->defaultFont().family() == "Arial" && document->defaultFont().pointSize() == 17 &&
              document->documentMargin() == 24 && title.blockFormat().lineHeight() == 168 &&
              title.blockFormat().bottomMargin() == 13 && titleFormat.fontPointSize() == 27 &&
              titleFormat.foreground().color() == QColor("#123456"), "saved manual styles apply after startup");
        bool highlighted = false;
        for (QTextBlock block = title.next(); block.isValid(); block = block.next())
        {
            for (auto it = block.begin(); !it.atEnd(); ++it)
            {
                const auto format = it.fragment().charFormat();
                if (format.foreground().color() == QColor("#b43244") && !format.fontItalic())
                    highlighted = true;
                if (format.isAnchor()) check(format.foreground().color() == QColor("#003381"), "saved manual link color");
            }
        }
        check(highlighted, "manual emphasis keeps its saved highlight color");

        // 本文内だけにある語で検索し、0件表示から同じ文書へ戻る。
        search.setText("ファイルを棚");
        check(results.text() == "1件" && document->begin().text() == pages.first().title, "manual full-text search");
        search.setText("検索に存在しない文字列_34177");
        check(results.text() == "0件" && stack.currentWidget() == &widget<QWidget>(window, "manualNoResultsPage"),
              "manual search displays zero results");
        search.clear();
        check(stack.currentWidget() == &browser && results.text() == QString("全%1件").arg(pages.size()),
              "clearing the search restores the page and result count");

        for (const QUrl &url : links)
        {
            check(url.scheme() == "timetable" && !url.hasQuery() && !url.hasFragment(), qPrintable(url.toString()));
            const QString target = url.path().mid(1);
            if (url.host() == "topic")
            {
                check(pageById.contains(target), qPrintable("broken topic link: " + target));
                const int index = pageById.value(target);
                browser.anchorClicked(url);
                check(tree.currentItem() == pageItems[index] && document->begin().text() == pages[index].title,
                      "manual topic link selects its destination");
            }
            else if (url.host() == "tab")
            {
                bool ok = false;
                const int index = target.toInt(&ok);
                check(target == "student-schedule" || (ok && index >= 0 && index < tabNames.size()),
                      qPrintable("broken tab link: " + target));
                browser.anchorClicked(url);
                const QString expected = target == "student-schedule" ? "studentScheduleTab" : tabNames[index];
                check(tabs.currentWidget()->objectName() == expected, qPrintable(url.toString()));
            }
            else
            {
                bool ok = false;
                const int index = target.toInt(&ok);
                check(url.host() == "settings" && ok && index >= 0 && index < settingsNames.size(),
                      qPrintable("broken settings link: " + target));
                QTimer::singleShot(0, [expected = settingsNames[index]]()
                {
                    auto *dialog = QApplication::activeModalWidget();
                    check(dialog != nullptr, "manual link opens settings");
                    auto &settingsTabs = widget<QTabWidget>(*dialog, "settingsTabWidget");
                    check(settingsTabs.currentWidget()->objectName() == expected, "settings link opens the right tab");
                    widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Cancel)->click();
                });
                browser.anchorClicked(url);
            }
        }

        // 画像を追加するときは、本文からの相対パスでリソースを読める。
        ManualPage withImage = pages.first();
        withImage.markdown += "\n![テスト画像](../images/manualTestImage.ppm)\n";
        renderManualPage(document, withImage, {});
        const QUrl image("../images/manualTestImage.ppm");
        const auto resource = document->resource(QTextDocument::ImageResource, image);
        check(resource.isValid() && (resource.canConvert<QImage>() || !QImage::fromData(resource.toByteArray()).isNull()),
              "relative Markdown image loads from the resource");
    }

    const QByteArray obsolete("# OLD\n\n## 外部マニュアル {old}\n");
    put(external, obsolete);
    put(oldDefault, obsolete);
    MainWindow reopened(weekPath, nullptr, localRoot);
    check(widget<QTextBrowser>(reopened, "manualBrowser").document()->begin().text() == pages.first().title,
          "old manual files are ignored");
    check(read(external) == obsolete && read(oldDefault) == obsolete, "old manual files are left intact");

    check(QVersionNumber::fromString(QStringLiteral("0.4.00")).normalized() == QVersionNumber(0, 4) &&
          QVersionNumber::fromString(QStringLiteral("0.4.01")) == QVersionNumber(0, 4, 1) &&
          QVersionNumber::fromString(QStringLiteral("0.4.08")) < QVersionNumber::fromString(QStringLiteral("0.4.09")),
          "Qt reads zero-padded version components as decimal");
}

void exerciseLocalData(const QString &base)
{
    const QString legacyState = base + "/data/appState.json";
    const QString master = base + "/data/master.json";
    const QString firstRoot = base + "/local-a";
    const QString secondRoot = base + "/local-b";
    const LocalData first(base, firstRoot);
    const LocalData second(base, secondRoot);
    const QString localState = first.filePath("appState.json");
    const QString localSettings = first.filePath("localSettings.json");
    const QString scanDir = base + "/scan";
    const QString localExport = base + "/device-pdf";
    check(QDir().mkpath(scanDir) && QDir().mkpath(localExport), "create artificial PDF folders");
    check(first.directory() == LocalData(base + "/./", firstRoot).directory(), "normalized installation path");
#ifdef Q_OS_WIN
    check(first.directory() == LocalData(QDir::toNativeSeparators(base.toUpper()), firstRoot).directory(),
          "case and separator variants share Windows state");
#endif
    check(first.directory() != LocalData(scanDir, firstRoot).directory(), "separate install in same profile");

    const QByteArray legacy = R"({"mainTabIndex":3,"scheduleMonday":"2026-09-07","scheduleEditLocked":false,"windowGeometry":"invalid!"})";
    put(legacyState, legacy);
    put(master, QJsonDocument(QJsonObject{{"scheduleEditLockedOnStartup", 1}, {"scheduleEditPassword", -11235},
        {"schedulePdfOutputDir", "shared-pdf"}, {"guidanceReportPdfDir", scanDir},
        {"guidanceReportPdfOutputDir", base + "/unavailable"}, {"futureKey", "retained"}}).toJson());

    QSize savedSize;
    {
        MainWindow window({}, nullptr, firstRoot);
        auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
        check(tabs.currentWidget()->objectName() == "exportTab", "old numbered tab migrates");
        check(widget<QPushButton>(window, "scheduleEditModeButton").text().contains("閲覧モード"),
              "shared startup policy overrides saved edit mode");
        const auto migrated = QJsonDocument::fromJson(read(localState)).object();
        check(migrated.value("scheduleMonday") == "2026-09-07" && !migrated.contains("windowGeometry"),
              "valid week migrates and invalid geometry is ignored");
        const auto settings = QJsonDocument::fromJson(read(localSettings)).object();
        check(settings.size() == 1 && settings.value("guidanceReportPdfDir") == scanDir,
              "available absolute PDF path migrates without relative or unavailable paths");
        const QByteArray masterBeforeEdit = read(master);
        editPdfDirectories(window, "shared-pdf", scanDir, localExport);
        check(read(master) == masterBeforeEdit && !masterBeforeEdit.contains(localExport.toUtf8()),
              "local absolute path is excluded from master");
        check(QJsonDocument::fromJson(read(localSettings)).object().value("schedulePdfOutputDir") == localExport,
              "local absolute path saved immediately");
        tabs.setCurrentIndex(1);
        window.resize(780, 640);
        savedSize = window.size();
        answerDialog(QMessageBox::No);
        check(window.close(), "close saves local state");
        check(read(legacyState) == legacy, "old state unchanged after migrate and close");
        check(read(master) == masterBeforeEdit, "closing does not write master");
        QDirIterator backups(base + "/backups", {"appState.json", "localSettings.json"}, QDir::Files, QDirIterator::Subdirectories);
        check(!backups.hasNext(), "state and local settings excluded from shared backups");
        check(!QFileInfo::exists(first.filePath("logs/tabs.log")), "diagnostics are opt-in");
    }

    QJsonObject updatedMaster = QJsonDocument::fromJson(read(master)).object();
    const QByteArray updatedState = R"({"mainTabName":"teacherTab","scheduleEditLocked":false})";
    updatedMaster["guidanceReportPdfDir"] = localExport;
    updatedMaster["scheduleEditLockedOnStartup"] = 0;
    put(legacyState, updatedState);
    put(master, QJsonDocument(updatedMaster).toJson());
    {
        MainWindow window({}, nullptr, firstRoot);
        check(widget<QTabWidget>(window, "mainTabWidget").currentIndex() == 1, "local tab survives legacy replacement");
        check(widget<QLabel>(window, "studentScheduleWeekLabel").text().contains("2026年9月7日"), "saved week restores");
        check(window.size() == savedSize, "saved window size restores");
        editPdfDirectories(window, localExport, scanDir, "shared-new", true);
        editPdfDirectories(window, "shared-new", "C:/SCAN");
        const auto shared = QJsonDocument::fromJson(read(master)).object();
        check(shared.value("schedulePdfOutputDir") == "shared-new" && shared.value("futureKey") == "retained" &&
              shared.value("guidanceReportPdfDir") == localExport && shared.value("scheduleEditPassword") == -11235,
              "relative update preserves legacy absolute path, password and unknown master fields");
        check(QJsonDocument::fromJson(read(localSettings)).object().isEmpty(), "relative selection and clear discard overrides");
    }
    {
        MainWindow window({}, nullptr, secondRoot);
        check(widget<QTabWidget>(window, "mainTabWidget").currentWidget()->objectName() == "teacherTab",
              "second terminal independently migrates legacy state");
        check(widget<QPushButton>(window, "scheduleEditModeButton").text().contains("編集モード"),
              "shared policy may allow previous edit mode to restore");
        editPdfDirectories(window, "shared-new", localExport);
        check(read(legacyState) == updatedState, "independent migration never writes legacy state");
        check(QFileInfo::exists(second.filePath("localSettings.json")), "independent local settings marker");

        // 人工の週ファイルを実際の選択ダイアログで開き、選択先の保存を確認する。
        widget<QPushButton>(window, "saveScheduleButton").click();
        const QString externalWeek = scanDir + "/2026-09-07.schedule";
        put(externalWeek, oldSchedule("2026-09-07"));
        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            check(dialog && dialog->directory().absolutePath() == base + "/schedules", "schedule dialog initial folder");
            dialog->setDirectory(scanDir);
            dialog->selectFile(externalWeek);
            static_cast<QDialog *>(dialog)->accept();
        });
        widget<QAction>(window, "actionScheduleLoad").trigger();
        check(QJsonDocument::fromJson(read(second.filePath("localSettings.json"))).object()
                  .value("lastScheduleOpenDirectory") == scanDir,
              "schedule file dialog remembers selected directory locally");
    }
    {
        MainWindow window({}, nullptr, secondRoot);
        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            check(dialog && dialog->directory().absolutePath() == scanDir, "schedule dialog restores directory after restart");
            dialog->reject();
        });
        widget<QAction>(window, "actionScheduleLoad").trigger();
    }

    // 旧設定から開き、各端末のチェックボックスが独立して保存されることを確認する。
    const QByteArray masterBeforePdfSettings = read(master);
    const auto checkPdfSettings = [](MainWindow &window, bool exportEnabled, bool splitEnabled, bool toggleExport)
    {
        QTimer::singleShot(0, [=]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog != nullptr, "open PDF settings");
            auto &exportBox = widget<QCheckBox>(*dialog, "openAfterPdfExportCheckBox");
            auto &splitBox = widget<QCheckBox>(*dialog, "openAfterGuidancePdfSplitCheckBox");
            check(exportBox.isChecked() == exportEnabled && splitBox.isChecked() == splitEnabled,
                  "PDF options restore independently");
            if (toggleExport) exportBox.setChecked(false);
            else splitBox.setChecked(false);
            widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
        });
        widget<QAction>(window, "actionSettings").trigger();
    };
    {
        MainWindow window({}, nullptr, firstRoot);
        checkPdfSettings(window, true, true, true);
        const auto options = QJsonDocument::fromJson(read(localSettings)).object();
        check(options.value("openAfterPdfExport").isBool() && !options.value("openAfterPdfExport").toBool() &&
              !options.contains("openAfterGuidancePdfSplit"), "only the edited PDF option is stored");
    }
    {
        MainWindow reopened({}, nullptr, firstRoot);
        checkPdfSettings(reopened, false, true, false);
        MainWindow secondDevice({}, nullptr, secondRoot);
        checkPdfSettings(secondDevice, true, true, false);
    }
    check(read(master) == masterBeforePdfSettings, "PDF Explorer options never change the shared master file");

    put(localState, "broken");
    put(localSettings, "broken");
    {
        MainWindow window({}, nullptr, firstRoot);
        check(widget<QTabWidget>(window, "mainTabWidget").currentIndex() == 0, "corrupt local state uses defaults without reimport");
        editPdfDirectories(window, "shared-new", "C:/SCAN");
    }
    put(legacyState, "broken");
    const QString thirdRoot = base + "/local-c";
    {
        MainWindow window({}, nullptr, thirdRoot);
        check(widget<QTabWidget>(window, "mainTabWidget").currentIndex() == 0, "corrupt legacy state uses defaults");
        check(QJsonDocument::fromJson(read(LocalData(base, thirdRoot).filePath("appState.json"))).object().isEmpty(),
              "corrupt legacy state marks initialization without importing invalid values");
    }

    const QString blockedRoot = base + "/blocked-file";
    put(blockedRoot, "a file blocks mkdir");
    MainWindow blocked({}, nullptr, blockedRoot);
    const QByteArray masterBeforeClose = read(master);
    answerDialog(QMessageBox::Ok);
    check(blocked.close(), "local write failure still permits close");
    check(read(legacyState) == "broken" && read(master) == masterBeforeClose, "failed local save never falls back to shared storage");
}

// 実際のPDF保存ボタンとファイル選択を通して、保存先とキャンセル時の動作を確認する。
void exerciseSchedulePdfExport(const QString &base, const QString &weekPath)
{
    const QString localRoot = base + "/local";
    const LocalData local(base, localRoot);
    QString error;
    check(local.writeObject("localSettings.json", {{"openAfterPdfExport", false}}, &error),
          "disable Explorer for the headless PDF export test");

    const QString destination = base + "/PDF 出力, #1";
    const QString targetPath = destination + "/時間割 (確認).pdf";
    check(QDir().mkpath(destination), "create non-default PDF destination");
    MainWindow window(weekPath, nullptr, localRoot);
    auto &exportButton = widget<QPushButton>(window, "schedulePdfOutputButton");
    QTimer selectPdf;
    QObject::connect(&selectPdf, &QTimer::timeout, [&]()
    {
        // 旧形式の時間割は一度保存し、次回以降は直接PDFの保存画面に進む。
        if (auto *confirm = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
        {
            check(confirm->windowTitle() == "PDF出力前の保存", "confirm save of the legacy schedule");
            confirm->button(QMessageBox::Yes)->click();
            return;
        }
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        check(dialog != nullptr, "open schedule PDF file dialog");
        selectPdf.stop();
        dialog->reject();
    });
    selectPdf.start(10);
    exportButton.click();
    check(QDir(base + "/schedulePDF").entryList({"*.pdf"}, QDir::Files).isEmpty() &&
          !window.statusBar()->currentMessage().contains("PDFを保存しました"), "cancel does not save or notify");

    QTimer::singleShot(0, [&]()
    {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->directory().absolutePath() != destination, "first dialog uses the default directory");
        dialog->setDirectory(destination);
        dialog->selectFile(targetPath);
        static_cast<QDialog *>(dialog)->accept();
    });
    exportButton.click();
    QPdfDocument pdf;
    check(pdf.load(targetPath) == QPdfDocument::Error::None && pdf.pageCount() > 0 &&
          window.statusBar()->currentMessage() == "時間割表PDFを保存しました", "PDF saves to the selected path");
    check(QDir(destination).entryList(QDir::Files | QDir::Hidden) == QStringList{"時間割 (確認).pdf"},
          "temporary PDF is cleaned up");
}

// 実際の設定画面とPDFタブを通し、既存の入力を破棄する条件を確かめる。
void exerciseGuidanceReportPdf(const QString &base, const QString &weekPath)
{
    const QString master = base + "/data/master.json";
    put(master, R"({"guidanceReportPdfDir":"scan","scheduleEditConfirmOnUnlock":0})");
    check(QDir().mkpath(base + "/scan"), "create guidance PDF search directory");
    const QString latestPath = base + "/scan/latest.pdf";
    const QString selectedPath = base + "/selected.pdf";
    const auto writePdf = [](const QString &path, int pages)
    {
        QPdfWriter writer(path);
        QPainter painter(&writer);
        check(painter.isActive(), "create guidance PDF fixture");
        for (int page = 1; page < pages; ++page)
            check(writer.newPage(), "add guidance PDF fixture page");
    };
    writePdf(latestPath, 2);
    writePdf(selectedPath, 1);
    const QString largePath = base + "/100-pages.pdf";
    const QString brokenPath = base + "/broken.pdf";
    writePdf(largePath, 100);
    put(brokenPath, "invalid PDF");

    const QString key = "skipGuidanceReportPdfDiscardConfirmation";
    const QString localRoot = base + "/local";
    const LocalData local(base, localRoot);
    const QString settingsPath = local.filePath("localSettings.json");
    const auto setOption = [](MainWindow &window, bool expected, bool desired)
    {
        QTimer::singleShot(0, [=]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog != nullptr, "open guidance PDF settings");
            auto &box = widget<QCheckBox>(*dialog, "skipGuidanceReportPdfDiscardConfirmationCheckBox");
            check(box.isChecked() == expected, "guidance discard checkbox reflects the local setting");
            box.setChecked(desired);
            widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
        });
        widget<QAction>(window, "actionSettings").trigger();
    };
    const auto choosePdf = [](MainWindow &window, const QString &path)
    {
        QTimer::singleShot(0, [path]()
        {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            check(dialog != nullptr, "open guidance PDF file dialog");
            dialog->selectFile(path);
            static_cast<QDialog *>(dialog)->accept();
        });
        widget<QPushButton>(window, "guidanceReportPdfOpenButton").click();
    };
    // ファイル選択後に続けて表示されるメッセージにも応答する。
    const auto expectMessage = [](const QString &title, QMessageBox::StandardButton answer, auto operation)
    {
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&]()
        {
            auto *message = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!message) return;
            check(message->windowTitle() == title && message->button(answer), "expected guidance PDF message");
            timer.stop();
            message->button(answer)->click();
        });
        timer.start(10);
        operation();
        check(!timer.isActive(), "guidance PDF message was shown");
    };

    // 想定外の確認が出た場合は、CTestのタイムアウトを待たずに失敗させる。
    QTimer unexpectedDialog;
    QObject::connect(&unexpectedDialog, &QTimer::timeout, []()
    {
        if (const auto *modal = QApplication::activeModalWidget())
            check(false, qPrintable("unexpected guidance PDF dialog: " + modal->windowTitle()));
    });
    unexpectedDialog.start(2000);

    {
        MainWindow window(weekPath, nullptr, localRoot);
        check(!QJsonDocument::fromJson(read(settingsPath)).object().contains(key), "legacy local settings omit the option");
        auto &latest = widget<QPushButton>(window, "guidanceReportPdfLatestButton");
        auto &page = widget<QLabel>(window, "guidanceReportPdfPageLabel");
        auto &name = widget<QLineEdit>(window, "guidanceReportPdfStudentEdit");
        auto &subject = widget<QLineEdit>(window, "guidanceReportPdfSubjectEdit");
        choosePdf(window, selectedPath);
        check(page.text().contains("selected.pdf"), "load the chosen guidance PDF");
        name.setText("手入力の生徒");
        subject.setText("手入力の教科");
        const auto hasDraft = [&]()
        {
            return name.text() == "手入力の生徒" && subject.text() == "手入力の教科";
        };
        expectMessage("PDFの入力を破棄", QMessageBox::No, [&]() { latest.click(); });
        check(page.text().contains("selected.pdf") && hasDraft(), "missing option still confirms replacement");

        const QByteArray masterBefore = read(master);
        setOption(window, false, true);
        check(read(master) == masterBefore, "enabling the guidance discard option preserves shared settings");
        check(QJsonDocument::fromJson(read(settingsPath)).object().value(key) == QJsonValue(true),
              "save the enabled option as a local boolean");
        latest.click();
        check(page.text().contains("latest.pdf") && name.text().isEmpty() && subject.text().isEmpty(),
              "latest PDF replaces input immediately after enabling the option");
        name.setText("手入力の生徒");
        choosePdf(window, selectedPath);
        check(page.text().contains("selected.pdf") && name.text().isEmpty(),
              "chosen PDF also replaces input without confirmation");

        auto &date = widget<QDateEdit>(window, "guidanceReportPdfDateEdit");
        date.setDate(QDate(2026, 9, 7));
        auto &teacher = widget<QListWidget>(window, "guidanceReportPdfTeacherList");
        check(teacher.count() >= 2, "guidance PDF fixture has two teachers");
        teacher.setCurrentRow(0);
        name.setText("手入力の生徒");
        subject.setText("手入力の教科");
        expectMessage("PDFの入力を破棄", QMessageBox::No, [&]() { teacher.setCurrentRow(1); });
        check(teacher.currentRow() == 0 && hasDraft(), "teacher change still confirms discard");
        expectMessage("PDFの入力を破棄", QMessageBox::No, [&]() { date.setDate(QDate(2026, 9, 8)); });
        check(date.date() == QDate(2026, 9, 7) && hasDraft(), "date change still confirms discard");
        expectMessage("PDFの入力を破棄", QMessageBox::No, [&]()
        {
            check(!window.close() && hasDraft(), "window close still confirms discard");
        });

        for (const QString &invalidPath : {brokenPath, largePath})
        {
            expectMessage("PDF読み込みエラー", QMessageBox::Ok, [&]()
            {
                choosePdf(window, invalidPath);
            });
            check(page.text().contains("selected.pdf") && hasDraft(), "prevalidation failure preserves both PDF and input");
        }
    }
    {
        MainWindow reopened(weekPath, nullptr, localRoot);
        const QByteArray masterBefore = read(master);
        setOption(reopened, true, false);
        check(read(master) == masterBefore, "disabling the guidance discard option preserves shared settings");
        check(QJsonDocument::fromJson(read(settingsPath)).object().value(key) == QJsonValue(false),
              "save the disabled option as a local boolean");
        choosePdf(reopened, latestPath);
        auto &name = widget<QLineEdit>(reopened, "guidanceReportPdfStudentEdit");
        name.setText("手入力の生徒");
        expectMessage("PDFの入力を破棄", QMessageBox::No, [&]()
        {
            choosePdf(reopened, selectedPath);
        });
        check(name.text() == "手入力の生徒", "disabling restores the confirmation immediately");
    }
    {
        MainWindow reopened(weekPath, nullptr, localRoot);
        setOption(reopened, false, false);
    }
    put(settingsPath, QJsonDocument(QJsonObject{{key, "true"}}).toJson());
    {
        MainWindow invalid(weekPath, nullptr, localRoot);
        setOption(invalid, false, false);
    }
}

// PDFレンダラーの透明部分は白い用紙として明るさを判定する。
bool darkOnPaper(QRgb pixel)
{
    return (255 - qGray(pixel)) * qAlpha(pixel) > 255 * 80;
}

// 表の右側の空欄を縦に走査し、罫線の位置をmmに変換する。
QList<qreal> horizontalRules(QPdfDocument &pdf, int page)
{
    const QImage image = pdf.render(page, QSize(840, 1188));
    check(!image.isNull(), "render the printed roster page");
    QList<qreal> lines;
    bool previousDark = false;
    for (int y = 0; y < image.height(); ++y)
    {
        const bool dark = darkOnPaper(image.pixel(700, y));
        if (dark && !previousDark)
            lines.append(y / 4.0);
        previousDark = dark;
    }
    return lines;
}

void exerciseStudentListPrint(const QString &base, const QString &weekPath)
{
    QTimer unexpectedDialog;
    QObject::connect(&unexpectedDialog, &QTimer::timeout, []()
    {
        if (const auto *modal = QApplication::activeModalWidget())
            check(false, qPrintable("unexpected roster dialog: " + modal->windowTitle()));
    });
    unexpectedDialog.start(3000);

    const QString studentsPath = base + "/data/students.json";
    const QString masterPath = base + "/data/master.json";
    const bool hasJapaneseFonts = !QFontDatabase::families(QFontDatabase::Japanese).isEmpty();
    const QString firstGrade = hasJapaneseFonts ? "中1" : "G1";
    const QString secondGrade = hasJapaneseFonts ? "中2" : "G2";
    auto rosterMaster = QJsonDocument::fromJson(read(masterPath)).object();
    rosterMaster["grades"] = QJsonArray{firstGrade, secondGrade};
    put(masterPath, QJsonDocument(rosterMaster).toJson());

    QJsonArray students;
    for (int i = 20; i >= 1; --i)
        students.append(QJsonObject{{"name", QString("Student%1").arg(i, 2, 10, QChar('0'))}, {"school", "First School"}});
    const QByteArray original = QJsonDocument(QJsonObject{{"version", 2}, {"gradeStudents", QJsonArray{
        QJsonObject{{"grade", secondGrade}, {"students", QJsonArray{QJsonObject{{"name", "Last Student"}, {"school", "Second School"}}}}},
        QJsonObject{{"grade", firstGrade}, {"students", students}},
    }}}).toJson();
    put(studentsPath, original);

    const StudentListPrint::Settings defaults;
    check(defaults.rowsPerPage == 20 && defaults.blankColumns == 1 && defaults.fontPointSize == 11, "roster print defaults");
    const auto invalid = StudentListPrint::Settings::fromSettings(
        {{"studentListPrintRowsPerPage", 0}, {"studentListPrintBlankColumns", "wide"}, {"studentListPrintSchoolWidthMm", -500}});
    check(invalid.rowsPerPage == 1 && invalid.blankColumns == 1 && invalid.schoolWidthMm == 22, "bound malformed stored fields");
    const auto overlapping = StudentListPrint::Settings::fromSettings({
        {"studentListPrintBlankColumns", 5}, {"studentListPrintSchoolWidthMm", 70},
        {"studentListPrintLeftMarginMm", 40}, {"studentListPrintRightMarginMm", 40},
    });
    check(overlapping.toSettings() == defaults.toSettings(), "restore a printable layout when stored fields cannot fit");
    StudentListPrint::Settings tooDense;
    tooDense.rowsPerPage = 40;
    tooDense.fontPointSize = 18;
    check(!tooDense.validationError().isEmpty(), "reject rows that are too short for the configured text");

    // 実ウィンドウの出力ボタンからプレビューを開き、同じ描画シグナルをPDFへ送って結果を調べる。
    const auto printFromPreview = [&](MainWindow &window, const QString &path, int dpi, int pageCount, const StudentListPrint::Settings &settings)
    {
        auto &button = widget<QPushButton>(window, "studentListPrintButton");
        auto &tabs = widget<QTabWidget>(window, "mainTabWidget");
        tabs.setCurrentWidget(&widget<QWidget>(window, "exportTab"));
        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog && dialog->objectName() == "studentListPrintPreviewDialog", "open print preview from output tab");
            auto *preview = dialog->findChild<QPrintPreviewWidget *>();
            check(preview && preview->pageCount() == pageCount && preview->orientation() == QPageLayout::Portrait,
                  "preview page count and A4 portrait orientation");
            preview->setCurrentPage(pageCount);
            check(preview->currentPage() == pageCount, "preview can navigate to last page");

            QPrinter printer;
            printer.setOutputFormat(QPrinter::PdfFormat);
            printer.setOutputFileName(path);
            printer.setResolution(dpi);
            check(StudentListPrint::configurePrinter(printer, settings).isEmpty(), "configure test PDF printer");
            emit preview->paintRequested(&printer);
            dialog->reject();
        });
        button.click();
        check(read(studentsPath) == original, "printing does not modify student data or order on disk");
    };

    StudentListPrint::Settings updated;
    updated.rowsPerPage = 10;
    updated.blankColumns = 3;
    updated.fontPointSize = 12;
    updated.lineWidthPt = 1.0;
    updated.gradeWidthMm = 20;
    updated.nameWidthMm = 31;
    updated.schoolWidthMm = 39;
    updated.topMarginMm = 12;
    updated.bottomMarginMm = 16;
    updated.leftMarginMm = 14;
    updated.rightMarginMm = 18;
    const QString initialPath = base + "/roster-initial.pdf";
    const QString higherDpiPath = base + "/roster-higher-dpi.pdf";
    {
        MainWindow window(weekPath, nullptr, base + "/local");
        printFromPreview(window, initialPath, 72, 2, defaults);
        printFromPreview(window, higherDpiPath, 600, 2, defaults);

        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog != nullptr, "open roster settings");
            auto &tabs = widget<QTabWidget>(*dialog, "settingsTabWidget");
            tabs.setCurrentWidget(&widget<QWidget>(*dialog, "scheduleOutputTab"));
            auto *save = widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Save);
            check(save != nullptr, "find settings save button");
            for (const auto &field : StudentListPrint::integerFields)
            {
                auto &input = widget<QSpinBox>(*dialog, qPrintable(QString::fromLatin1(field.key) + "SpinBox"));
                check(input.value() == defaults.*field.value, "legacy master uses roster defaults");
                input.setValue(updated.*field.value);
            }
            widget<QDoubleSpinBox>(*dialog, "studentListPrintLineWidthPtSpinBox").setValue(updated.lineWidthPt);
            auto &leftMargin = widget<QSpinBox>(*dialog, "studentListPrintLeftMarginMmSpinBox");
            auto &rightMargin = widget<QSpinBox>(*dialog, "studentListPrintRightMarginMmSpinBox");
            auto &blankColumns = widget<QSpinBox>(*dialog, "studentListPrintBlankColumnsSpinBox");
            leftMargin.setValue(40);
            rightMargin.setValue(40);
            blankColumns.setValue(5);
            answerDialog(QMessageBox::Ok);
            save->click();
            check(QApplication::activeModalWidget() == dialog, "invalid roster layout keeps settings dialog open");
            leftMargin.setValue(updated.leftMarginMm);
            rightMargin.setValue(updated.rightMarginMm);
            blankColumns.setValue(updated.blankColumns);
            save->click();
        });
        widget<QAction>(window, "actionSettings").trigger();
    }

    QPdfDocument initial;
    QPdfDocument higherDpi;
    check(initial.load(initialPath) == QPdfDocument::Error::None &&
          higherDpi.load(higherDpiPath) == QPdfDocument::Error::None, "load actual roster PDFs");
    check(initial.pageCount() == 2 && higherDpi.pageCount() == 2 &&
          initial.pagePointSize(0) == QPageSize(QPageSize::A4).sizePoints(), "21 students print on two A4 portrait pages");
    const QString firstPage = initial.getAllText(0).text();
    const QString lastPage = initial.getAllText(1).text();
    check(firstPage.contains(firstGrade) && firstPage.contains("First School") && lastPage.contains(secondGrade) &&
          lastPage.contains("Last Student") && lastPage.contains("Second School"), "grade, name and school on each page");
    check(firstPage.contains("Student01") && firstPage.indexOf("Student01") < firstPage.indexOf("Student20") &&
          !lastPage.contains("Student20"), "use roster order with first 20 students on page one");
    if (hasJapaneseFonts)
        for (const QString &heading : {"学年", "生徒名", "学校名"})
            check(firstPage.contains(heading) && lastPage.contains(heading), "repeat headings on every page");
    const auto firstRules = horizontalRules(higherDpi, 0);
    const auto lastRules = horizontalRules(higherDpi, 1);
    check(firstRules.size() == 22 && lastRules.size() == 3 && firstRules.mid(0, 3) == lastRules,
          "final page keeps the same header and row heights");
    const auto lowerDpiRules = horizontalRules(initial, 0);
    check(lowerDpiRules.size() == firstRules.size(), "same rules at different printer resolutions");
    for (qsizetype i = 0; i < firstRules.size(); ++i)
        check(qAbs(firstRules[i] - lowerDpiRules[i]) <= 0.5, "rule position stays within half a millimeter at 72 and 600 DPI");

    const auto master = [&]() { return QJsonDocument::fromJson(read(masterPath)).object(); };
    const auto hasStoredSettings = [&](const StudentListPrint::Settings &settings)
    {
        const auto stored = master();
        const auto expected = settings.toSettings();
        for (auto it = expected.constBegin(); it != expected.constEnd(); ++it)
            if (stored.value(it.key()) != it.value()) return false;
        return true;
    };
    check(hasStoredSettings(updated), "all roster settings are saved");
    {
        MainWindow reopened(weekPath, nullptr, base + "/local");
        const QString path = base + "/roster-custom.pdf";
        printFromPreview(reopened, path, 600, 3, updated);
        QPdfDocument pdf;
        check(pdf.load(path) == QPdfDocument::Error::None && pdf.pageCount() == 3, "saved row count is used after reopening");
        const QImage image = pdf.render(0, QSize(840, 1188));
        check(!image.isNull(), "render customized roster");
        for (const int x : {56, 136, 260, 416, 533, 650, 768})
        {
            bool hasRule = false;
            for (int dx = -2; dx <= 2; ++dx)
                hasRule |= darkOnPaper(image.pixel(x + dx, 88));
            check(hasRule, "custom columns, equally divided blank columns and side margins");
        }
        const auto rules = horizontalRules(pdf, 0);
        // 検出座標は罫線の先頭ピクセルなので、線の太さとレンダラーの丸めを見込む。
        check(rules.size() == 12 && qAbs(rules.first() - 12) <= 0.75 && qAbs(rules.last() - 281) <= 0.75,
              "custom top and bottom margins and row count");

        const auto previousSchedulePrint = master().value("schedulePrintFontPointSize");
        QTimer::singleShot(0, [&]()
        {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            check(dialog != nullptr, "open roster settings to reset");
            widget<QPushButton>(*dialog, "studentListPrintResetButton").click();
            widget<QDialogButtonBox>(*dialog, "buttonBox").button(QDialogButtonBox::Save)->click();
        });
        widget<QAction>(reopened, "actionSettings").trigger();
        check(hasStoredSettings(defaults) &&
              master().value("schedulePrintFontPointSize") == previousSchedulePrint, "reset only roster settings");
    }

    // ちょうど満員のページの後や、0件のときに余分なページを開始しない。
    const QString boundaryPath = base + "/roster-boundary.pdf";
    QPrinter printer;
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setOutputFileName(boundaryPath);
    check(StudentListPrint::configurePrinter(printer, defaults).isEmpty() &&
          StudentListPrint::render(printer, {}, defaults).isEmpty() && !QFile::exists(boundaryPath), "empty roster produces no PDF");
    const QList<StudentListPrint::Row> exactMultiple(40, {firstGrade, QString(160, QChar('W')), "First School"});
    check(StudentListPrint::render(printer, exactMultiple, defaults).isEmpty(), "print an exact multiple with long names");
    QPdfDocument exact;
    check(exact.load(boundaryPath) == QPdfDocument::Error::None && exact.pageCount() == 2, "no extra page for an exact multiple");
    const QString shortened = exact.getAllText(0).text();
    check(shortened.contains("…") && shortened.contains("First School") && !shortened.contains(QString(160, QChar('W'))),
          "long names are elided without obscuring the next cell");

    put(studentsPath, R"({"version":2,"gradeStudents":[]})");
    MainWindow empty(weekPath, nullptr, base + "/local");
    answerDialog(QMessageBox::Ok);
    widget<QPushButton>(empty, "studentListPrintButton").click();
}

QJsonObject sessionFixture(int ageSeconds = 0)
{
    const auto now = QDateTime::currentDateTimeUtc();
    return {{"schemaVersion", 1}, {"status", "running"}, {"version", "0.3.50"}, {"hostname", "OTHER-PC"},
            {"pid", QCoreApplication::applicationPid()}, {"sessionId", QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"startedAt", now.addSecs(-900).toString(Qt::ISODate)}, {"lastHeartbeat", now.addSecs(-ageSeconds).toString(Qt::ISODateWithMs)}};
}

QString fixtureSessionPath(const QString &base, const QJsonObject &record)
{
    return base + "/.timetable-status/" + record.value("status").toString() + '-' +
        record.value("sessionId").toString() + ".json";
}

void exerciseSharedSession(const QString &base, const QString &weekPath)
{
    QTimer unexpectedDialog;
    QObject::connect(&unexpectedDialog, &QTimer::timeout, [] {
        if (const auto *modal = QApplication::activeModalWidget())
            check(false, qPrintable("unexpected session-test dialog: " + modal->windowTitle()));
    });
    unexpectedDialog.start(2000);
    const auto cases = QJsonDocument::fromJson(read(":/fixtures/sharedStatusCases.json")).array();
    check(!cases.isEmpty(), "shared status fixtures are present");
    for (const auto &value : cases)
    {
        const auto test = value.toObject();
        const QString root = base + "/status-cases/" + test.value("name").toString();
        auto record = sessionFixture(test.value("ageSeconds").toInt());
        const auto fields = test.value("fields").toObject();
        for (auto field = fields.constBegin(); field != fields.constEnd(); ++field) record.insert(field.key(), field.value());
        const QString path = test.contains("rename") ? root + "/.timetable-status/" + test.value("rename").toString() :
                                                       fixtureSessionPath(root, record);
        const QByteArray bytes = test.contains("contents") ? test.value("contents").toString().toUtf8() :
                                                              QJsonDocument(record).toJson();
        put(path, bytes);
        const auto found = SharedSession::inspect(root);
        check(found.size() == 1 && found[0].active == test.value("active").toBool(), qPrintable(test.value("name").toString()));
        SharedSession::Running rejected(root);
        QList<SharedSession::Record> blockers;
        QString error;
        check(!rejected.start(&blockers, &error) && blockers.size() == 1 && read(path) == bytes, "fixture prevents startup without altering state");
    }

    const QString recovery = base + "/recovery";
    auto stale = sessionFixture(360);
    const auto stalePath = fixtureSessionPath(recovery, stale);
    put(stalePath, QJsonDocument(stale).toJson());
    auto confirmed = SharedSession::inspect(recovery);
    check(confirmed.size() == 1 && confirmed[0].recoverable, "remote PID is not checked locally");
    stale["lastHeartbeat"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    put(stalePath, QJsonDocument(stale).toJson());
    check(!SharedSession::clearAfterConfirmation(recovery, confirmed) && QFile::exists(stalePath), "refreshed heartbeat cannot be released");
    stale["lastHeartbeat"] = QDateTime::currentDateTimeUtc().addSecs(-360).toString(Qt::ISODate);
    put(stalePath, QJsonDocument(stale).toJson());
    confirmed = SharedSession::inspect(recovery);
    check(SharedSession::clearAfterConfirmation(recovery, confirmed) && SharedSession::inspect(recovery).isEmpty(), "confirmed old session is released");

    const QString broken = base + "/broken/.timetable-status";
    put(broken, "not a directory");
    QList<SharedSession::Record> blockers;
    QString error;
    SharedSession::Running badFolder(base + "/broken");
    check(!badFolder.start(&blockers, &error) && read(broken) == "not a directory", "inaccessible status directory prevents startup");

    QCoreApplication::setApplicationVersion("0.3.50");
    SharedSession::Running session(base), duplicate(base), independent(recovery);
    check(session.start(&blockers, &error), qPrintable("initial start: " + error));
    check(!duplicate.start(&blockers, &error), "second startup in the same folder is blocked");
    check(QProcess::execute(QCoreApplication::applicationFilePath(), {"--shared-session-probe"}) == 1,
          "another process in the same folder is blocked");
    check(independent.start(&blockers, &error) && independent.finish(), "different folders can run together");
    const auto records = SharedSession::inspect(base, {}, true);
    check(records.size() == 1 && records[0].active, "first start publishes an active record");
    const auto ownPath = records[0].path;
    const auto initial = read(ownPath);

    // 保存確認をキャンセルしても、メインウィンドウと起動記録を引き続き保持する。
    MainWindow window(weekPath, nullptr, base + "/local");
    QObject::connect(&window, &MainWindow::closeCancelled, &window, [&session] { session.notifyCloseCancelled(); });
    window.show();
#ifdef Q_OS_WIN
    auto request = sessionFixture();
    request["status"] = "updating";
    request["updateMethod"] = "updater";
    request["targetVersion"] = "0.3.51";
    request["hostname"] = records[0].fields.value("hostname");
    request["closingSessionId"] = records[0].fields.value("sessionId");
    const auto requestPath = fixtureSessionPath(base, request);
    put(requestPath, QJsonDocument(request).toJson());
#endif
    widget<QLineEdit>(window, "studentNameInput").setText("編集中");
    answerDialog(QMessageBox::Cancel);
    check(!window.close() && read(ownPath) == initial, "cancel keeps the running record");
#ifdef Q_OS_WIN
    const auto reply = base + "/.timetable-status/cancel-" + request.value("sessionId").toString() + ".ack";
    check(QFile::exists(reply) && QFile::remove(reply) && QFile::remove(requestPath), "cancel notifies the updater waiting for this session");
#endif

    const auto remote = sessionFixture();
    const auto remotePath = fixtureSessionPath(base, remote);
    const auto remoteBytes = QJsonDocument(remote).toJson();
    put(remotePath, remoteBytes);
    QEventLoop loop;
    int warnings = 0;
    session.monitor([&](const QString &message, const QList<SharedSession::Record> &conflicts) {
        check(message.isEmpty() && conflicts.size() == 1 && conflicts[0].path == remotePath, "running monitor reports the other session");
        warnings++;
        loop.quit();
    });
    QTimer::singleShot(SharedSession::HeartbeatMs + 5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(warnings == 1 && read(ownPath) != initial, "timer writes heartbeat and warns about concurrent sessions");

    // 同じパスの内容が変わったときは責任範囲が不明なので、上書きせず次回の更新に備える。
    const auto lastGood = read(ownPath);
    put(ownPath, remoteBytes);
    check(!session.heartbeat(&error) && read(ownPath) == remoteBytes, "failed heartbeat leaves a changed file untouched");
    put(ownPath, lastGood);
    check(session.heartbeat(&error), "heartbeat can retry after the error clears");
    QTimer discardEdits;
    QObject::connect(&discardEdits, &QTimer::timeout, [] {
        auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!dialog) return;
        check((dialog->windowTitle() == "生徒データの変更" || dialog->windowTitle() == "時間割の保存") &&
              dialog->button(QMessageBox::No), "expected student or schedule discard confirmation");
        dialog->button(QMessageBox::No)->click();
    });
    discardEdits.start(20);
    check(window.close(), "window closes normally after discard confirmation");
    discardEdits.stop();
    check(session.finish() && !QFile::exists(ownPath) && read(remotePath) == remoteBytes, "normal exit removes only its own session");
    check(QFile::remove(remotePath) && session.start(&blockers, &error) && session.finish(), "normal exit allows another start");
}

int runIsolated(const QStringList &arguments)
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

    if (arguments.contains("--schedule-operations") || arguments.contains("--schedule-benchmark"))
    {
        MainWindow window(weekPath, nullptr, base + "/local");
        window.show();
        QApplication::processEvents();
        if (arguments.contains("--schedule-benchmark")) ScheduleOperationsTest::benchmark(window, arguments);
        else ScheduleOperationsTest::exercise(window, weekPath, nextWeekPath);
        return 0;
    }
    if (arguments.contains("--shared-session"))
    {
        exerciseSharedSession(base, weekPath);
        return 0;
    }
    if (arguments.contains("--local-launch"))
    {
        exerciseLocalLaunch(base, weekPath, nextWeekPath);
        return 0;
    }
    if (arguments.contains("--manual"))
    {
        exerciseManual(base, weekPath);
        return 0;
    }
    if (arguments.contains("--tab-navigation"))
    {
        exerciseTabNavigation(base, weekPath);
        return 0;
    }
    if (arguments.contains("--settings"))
    {
        exerciseSettings(base, weekPath);
        return 0;
    }
    if (arguments.contains("--edit-mode"))
    {
        exerciseEditMode(base, studentsPath, weekPath);
        return 0;
    }
    if (arguments.contains("--student-schedule-sending"))
    {
        exerciseStudentScheduleSending(weekPath, nextWeekPath);
        return 0;
    }
    if (arguments.contains("--salary"))
    {
        exerciseSalary(base, weekPath);
        return 0;
    }
    if (arguments.contains("--report-output"))
    {
        exerciseReportOutput(base, weekPath);
        return 0;
    }
    if (arguments.contains("--week-storage"))
    {
        exerciseWeekStorage(base, weekPath, nextWeekPath);
        return 0;
    }
    if (arguments.contains("--student-list-print"))
    {
        exerciseStudentListPrint(base, weekPath);
        return 0;
    }
    if (arguments.contains("--pdf-export"))
    {
        exerciseSchedulePdfExport(base, weekPath);
        return 0;
    }
    if (arguments.contains("--local-data"))
    {
        QTimer unexpectedDialog;
        QObject::connect(&unexpectedDialog, &QTimer::timeout, []()
        {
            if (const auto *modal = QApplication::activeModalWidget())
                check(false, qPrintable("unexpected dialog: " + modal->windowTitle()));
        });
        unexpectedDialog.start(2000);
        exerciseLocalData(base);
        return 0;
    }
    if (arguments.contains("--guidance-report-pdf"))
    {
        exerciseGuidanceReportPdf(base, weekPath);
        return 0;
    }

    exerciseMemoEditor(studentsPath, weekPath, nextWeekPath);
    MainWindow reopened(weekPath, nullptr, base + "/local");
    auto &memo = widget<QTextEdit>(reopened, "student1MemoTextEdit");
    check(memo.isEnabled() && memo.toPlainText().isEmpty(), "cleared memo stays empty after restart and v5 reload");
    check(read(nextWeekPath) == oldSchedule("2026-09-14"), "reading future schedule leaves old file unchanged");

    const QString legacyPath = base + "/schedules/2026-08-31.schedule";
    const QByteArray legacy = R"({"version":1,"monday":"2026-08-31","days":["月"],"periods":["1限目"],
        "schedule":[[{"teacherName":"T","lessons":[{"student1Name":"A","student1Grade":"中1","student1Subject":"国語","student1Memo":"旧1",
        "student2Name":"A","student2Grade":"中1","student2Subject":"数学","student2Memo":"旧2"}]}]]})";
    put(legacyPath, legacy);
    MainWindow legacyWindow(legacyPath, nullptr, base + "/local");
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
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv);
    QStringList arguments = application.arguments();
    arguments.removeFirst();
    if (arguments.size() == 4 && arguments[0] == "--launch-probe")
        return static_cast<int>(LocalLaunch(arguments[1]).forward(arguments[2], arguments[3].toInt()));
    if (arguments.contains("--shared-session-probe"))
    {
        QCoreApplication::setApplicationVersion("0.3.50");
        SharedSession::Running session(QCoreApplication::applicationDirPath());
        QList<SharedSession::Record> blockers;
        QString error;
        return session.start(&blockers, &error) ? 0 : 1;
    }
    if (arguments.contains("--isolated"))
        return runIsolated(arguments);

    // アプリは実行ファイルの隣へ保存するため、テスト用の実行ファイルだけを一時フォルダーへ置く。
    QTemporaryDir directory;
    check(directory.isValid(), "temporary directory");
    const QString executable = application.applicationFilePath();
    const QString isolated = directory.filePath(QFileInfo(executable).fileName());
    check(QFile::copy(executable, isolated), "copy isolated test executable");
    arguments.append("--isolated");
    return QProcess::execute(isolated, arguments);
}
