#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QFile>
#include <QScopedValueRollback>
#include <QMessageBox>
#include <QStatusBar>

// 候補の書き込みでは表示や送信済み状態に触れない。
const LessonData &MainWindow::lessonAt(const ScheduleWeek &week, ScheduleCell cell) const
{
    const auto [row, column] = cell;
    return week.columns.at(dayIndexFromColumn(column)).at(teacherIndexFromColumn(column))
        .lessons.at(periodIndexFromTableRow(row)).at(studentIndexFromTableRow(row));
}

LessonData &MainWindow::mutableLesson(ScheduleWeek &week, ScheduleCell cell) const
{
    const auto [row, column] = cell;
    return week.columns[dayIndexFromColumn(column)][teacherIndexFromColumn(column)]
        .lessons[periodIndexFromTableRow(row)][studentIndexFromTableRow(row)];
}

bool MainWindow::setLessonAtCell(int row, int column, const LessonData &lesson)
{
    if (!isValidCellIndex(row, column)) return false;
    ScheduleWeek candidate = currentWeek;
    mutableLesson(candidate, {row, column}) = lesson;
    commitSchedule(candidate, {{row, column}}, {{row, column}});
    return true;
}

// 新しい結果が確定した時点でのみ、やり直しの分岐を捨てる。
void MainWindow::commitSchedule(const ScheduleWeek &candidate, const ScheduleCells &before,
                                const ScheduleCells &after, bool structural, bool replaceWeek)
{
    if (ScheduleSnapshot(currentWeek).matches(candidate)) return;
    if (history.isEmpty())
    {
        history.append({ScheduleSnapshot(currentWeek), {}, {}});
        historyIndex = 0;
    }
    if (history.size() > historyIndex + 1) history.remove(historyIndex + 1, history.size() - historyIndex - 1);
    history.append({ScheduleSnapshot(candidate), before, after, structural});
    ++historyIndex;
    pendingCut = {};
    applySnapshot(history.last().state, after, structural, replaceWeek);
    updateUndoRedoButtons();
}

// 送信操作は履歴に含めない。現在の送信印のうち通知が変わるものだけを外す。
void MainWindow::applySnapshot(const ScheduleSnapshot &state, const ScheduleCells &cells, bool structural, bool replaceWeek)
{
    // 授業だけの変更なら、変わらないセルの通知行は前後で相殺できる。
    const auto recipients = replaceWeek ? QList<StudentSchedule::Student>() : currentWeek.sentStudents.students();
    const auto affected = [&]() -> QVector<LessonRecord>
    {
        if (recipients.isEmpty()) return {};
        if (structural) return scheduleEntries();
        QVector<LessonRecord> records;
        for (const auto &cell : cells)
        {
            const auto &lesson = lessonAt(currentWeek, cell);
            if (!currentWeek.sentStudents.contains(lesson.studentGrade, lesson.studentName)) continue;
            const int day = dayIndexFromColumn(cell.second);
            const QString name = currentWeek.days.at(day);
            records.append({currentWeek.monday.addDays(DataIntegrity::calendarDayOffset(name)), name,
                            currentWeek.periods.at(periodIndexFromTableRow(cell.first)), {},
                            lesson.studentName, lesson.studentGrade, lesson.subject, day, 0, 0, 0});
        }
        return records;
    };
    const auto old = affected();
    currentWeek.days = state.days;
    currentWeek.periods = state.periods;
    currentWeek.columns = state.columns;
    if (replaceWeek) currentWeek.sentStudents = {};
    if (!recipients.isEmpty())
    {
        const auto changed = StudentSchedule::changedRecipients(old, affected(), recipients);
        for (const auto &[grade, name] : changed) currentWeek.sentStudents.remove(grade, name);
    }
}

// 容量色は同じコマ全体で変化する。
void MainWindow::refreshScheduleCells(const ScheduleCells &cells)
{
    QSet<ScheduleCell> periods;
    for (const auto &[row, column] : cells) periods.insert({periodIndexFromTableRow(row), column});
    for (const auto &[period, column] : std::as_const(periods))
        for (int slot = 0; slot < MaxStudentPerTeacher; ++slot)
            renderCell(tableRowOf(period, slot), column);
    renderStudentScheduleList();
}

void MainWindow::undoCellEdit() { moveHistory(-1); }
void MainWindow::redoCellEdit() { moveHistory(1); }

void MainWindow::moveHistory(int delta)
{
    if (scheduleEditLocked || editingRange || !currentWeek.monday.isValid() ||
        historyIndex + delta < 0 || historyIndex + delta >= history.size()) return;
    QScopedValueRollback<bool> guard(editingRange, true);
    if ((heldScheduleInput && !confirmDiscardHeldInput("履歴を移動")) || !updateCell()) return;
    const auto target = historyIndex + delta;
    if (target < 0 || target >= history.size()) return;
    const auto &transition = history.at(qMax(target, historyIndex));
    const auto cells = delta < 0 ? transition.before : transition.after;
    const auto &state = history.at(target).state;
    if (!history.at(historyIndex).state.matches(currentWeek) || state.columns.size() != state.days.size() ||
        state.columns.isEmpty() || state.periods.isEmpty())
    {
        QMessageBox::warning(this, "履歴", "時間割が履歴と一致しないため復元できません。");
        return;
    }
    pendingCut = {};
    applySnapshot(state, cells, transition.structural, false);
    historyIndex = target;
    if (transition.structural) renderTable();
    else refreshScheduleCells(cells);
    selectSchedule(cells, cells.value(0, {-1, -1}));
    updateUndoRedoButtons();
}

void MainWindow::clearCellEditHistory()
{
    pendingCut = {};
    history = {};
    historyIndex = -1;
    updateUndoRedoButtons();
}

bool MainWindow::confirmClearCellEditHistory(const QString &operationName, int warningEnabled)
{
    const bool shouldWarn =
        warningEnabled < 0
            ? scheduleEditConfirmOnHistoryClear != 0
            : warningEnabled != 0;

    if (!shouldWarn || history.isEmpty())
    {
        return true;
    }

    const auto answer = QMessageBox::question(
        this,
        operationName,
        operationName + "を行うと、元に戻す履歴が消えます。\n続けますか？",
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    return answer == QMessageBox::Yes;
}

// Undo・Redoボタンの有効状態を履歴に合わせる
void MainWindow::updateUndoRedoButtons()
{
    const bool enabled = !scheduleEditLocked && currentWeek.monday.isValid();
    ui->actionUndo->setEnabled(enabled && historyIndex > 0);
    ui->actionRedo->setEnabled(enabled && historyIndex + 1 < history.size());
    ui->undoButton->setEnabled(ui->actionUndo->isEnabled());
    ui->redoButton->setEnabled(ui->actionRedo->isEnabled());
}

// 現在の時間割が保存済みファイルと一致するか確認する
bool MainWindow::scheduleMatchesSavedFile()
{
    if (!currentWeek.monday.isValid())
    {
        return true;
    }

    QFile file(currentSchedulePath());

    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        return false;
    }

    const QString savedJson = QString::fromUtf8(file.readAll());

    return savedJson == scheduleToJson();
}

// 未保存の時間割を保存するか確認する
bool MainWindow::confirmSaveScheduleChanges(const QString &operationName)
{
    if (!updateCell()) return false;

    if (heldScheduleInput && scheduleToJson() == scheduleBaseline) return true;

    if (scheduleMatchesSavedFile())
    {
        return true;
    }

    const auto answer = QMessageBox::question(
        this,
        operationName,
        "保存している時間割と現在の内容が違います。\n保存しますか？",
        QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
        QMessageBox::Yes);

    if (answer == QMessageBox::Cancel)
    {
        return false;
    }

    if (answer == QMessageBox::Yes)
    {
        return saveScheduleToFile();
    }

    return true;
}
