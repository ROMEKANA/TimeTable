#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "scheduleWeekJson.h"

#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QInputDialog>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QTimer>
#include <QUuid>

namespace
{
const QString lessonMime = "application/x-timetable-lessons+json";
const ScheduleCell noCell{-1, -1};

ScheduleCells rectangle(ScheduleCell start, ScheduleCell end)
{
    ScheduleCells result;
    for (int row = qMin(start.first, end.first); row <= qMax(start.first, end.first); ++row)
        for (int col = qMin(start.second, end.second); col <= qMax(start.second, end.second); ++col)
            result.append({row, col});
    return result;
}

// 専用形式が壊れている場合はテキストへフォールバックしない。
QVector<LessonData> clipboardLessons(int capacity, QString *token = nullptr)
{
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime) return {};
    const bool custom = mime->hasFormat(lessonMime);
    const auto bytes = custom ? mime->data(lessonMime) : mime->text().toUtf8();
    const auto root = QJsonDocument::fromJson(bytes).object();
    const bool modern = custom || root.contains("format") || root.contains("cells") || root.contains("version");
    if (modern && (root.value("format") != "TimeTableLessons" || root.value("version").toInt() != 1 ||
                   !root.value("cells").isArray() || (root.contains("cutToken") && !root.value("cutToken").isString()))) return {};
    if (custom && token) *token = root.value("cutToken").toString();
    const auto array = modern ? root.value("cells").toArray() : QJsonArray{root};
    QVector<LessonData> result;
    for (const auto &value : array)
    {
        const auto object = value.toObject();
        if (modern && (!object.contains("studentName") || !object.contains("maxStudents"))) return {};
        const auto lesson = ScheduleWeekJson::decodeLesson(QJsonDocument(object).toJson(QJsonDocument::Compact));
        if (!lesson || lesson->maxStudents > capacity) return {};
        if (lessonDataIsEmpty(*lesson))
        {
            if (modern && !(*lesson == LessonData{})) return {};
            result.append(LessonData{});
        }
        else
        {
            if (lesson->studentGrade.trimmed().isEmpty() || lessonDataIsIncomplete(lesson->studentName, lesson->subject)) return {};
            result.append(*lesson);
        }
    }
    return result;
}
}

void MainWindow::refreshClipboard()
{
    QString token;
    clipboardCount = clipboardLessons(MaxStudentPerTeacher, &token).size();
    if (token != pendingCut.token) pendingCut = {};
    updateScheduleCellActions();
}

// 座標は常に行優先で保持し、Ctrl で現在位置を外したときは一番近いセルへ移す。
void MainWindow::selectSchedule(ScheduleCells cells, ScheduleCell current, bool reload)
{
    auto *table = ui->scheduleTable;
    auto *model = table->selectionModel();
    const QSignalBlocker block(table);
    scheduleDeselectTimer->stop();
    scheduleReclickedCell = QPersistentModelIndex();
    std::sort(cells.begin(), cells.end());
    cells.erase(std::unique(cells.begin(), cells.end()), cells.end());
    if (cells.isEmpty()) current = noCell;
    else if (!cells.contains(current))
    {
        auto distance = [current](ScheduleCell cell)
        {
            return qAbs(cell.first - current.first) + qAbs(cell.second - current.second);
        };
        current = *std::min_element(cells.cbegin(), cells.cend(),
            [&](ScheduleCell a, ScheduleCell b) { return distance(a) < distance(b); });
    }
    selectionCursor = current;
    selection = cells;
    if (reload || cells.isEmpty()) anchor = current;
    selectedRow = cells.size() == 1 ? current.first : -1;
    selectedColumn = cells.size() == 1 ? current.second : -1;
    QItemSelection ranges;
    for (const auto &[row, column] : std::as_const(cells))
    {
        const auto index = table->model()->index(row, column);
        ranges.select(index, index);
    }
    model->select(ranges, QItemSelectionModel::ClearAndSelect);
    model->setCurrentIndex(table->model()->index(current.first, current.second), QItemSelectionModel::NoUpdate);
    if (reload) loadScheduleEditor();
}

bool MainWindow::changeSelection(ScheduleCells cells, ScheduleCell current, bool extend)
{
    if (switchingScheduleCell || savingLessonMemo) return false;
    for (const auto &[row, column] : std::as_const(cells)) if (!isValidCellIndex(row, column)) return false;
    QScopedValueRollback<bool> guard(switchingScheduleCell, true);
    const auto previous = anchor;
    if (cells != selection && ((heldScheduleInput && !confirmDiscardHeldInput("選択を切り替え")) || !updateCell()))
    {
        selectSchedule(selection, selectionCursor, false);
        return false;
    }
    const bool changed = cells != selection;
    selectSchedule(cells, current, changed);
    if (extend && previous != noCell && !cells.isEmpty()) anchor = previous;
    return true;
}

// 表以外の入力欄には Qt 標準のショートカットを残す。
bool MainWindow::scheduleInput(QObject *object, QEvent *event)
{
    auto *table = ui->scheduleTable;
    if (object != table && object != table->viewport()) return false;
    const auto type = event->type();
    if (type == QEvent::KeyPress || type == QEvent::ShortcutOverride)
    {
        scheduleDeselectTimer->stop();
        auto *key = static_cast<QKeyEvent *>(event);
        const int code = key->key();
        QAction *action = nullptr;
        if (key->modifiers() == Qt::ControlModifier)
        {
            if (code == Qt::Key_C) action = ui->actionCopyCell;
            if (code == Qt::Key_V) action = ui->actionPasteCell;
            if (code == Qt::Key_X) action = ui->actionCutCell;
            if (code == Qt::Key_Z) action = ui->actionUndo;
            if (code == Qt::Key_Y) action = ui->actionRedo;
        }
        if (code == Qt::Key_Delete && !key->modifiers()) action = ui->actionClearCell;
        const bool arrow = code >= Qt::Key_Left && code <= Qt::Key_Down;
        if (!action && !arrow && code != Qt::Key_Escape) return false;
        event->accept();
        if (type == QEvent::ShortcutOverride) return true;
        scheduleDeselectTimer->stop();
        if (action)
        {
            if (action->isEnabled()) action->trigger();
            else if (action == ui->actionPasteCell && !scheduleEditLocked && !selection.isEmpty())
                statusBar()->showMessage(ui->pasteCellButton->toolTip(), 3000);
        }
        else if (!arrow)
        {
            dragStart = noCell;
            loadCell(-1, -1);
        }
        else
        {
            ScheduleCell next{table->currentRow(), table->currentColumn()};
            if (next == noCell) next = {0, 0};
            else
            {
                next.first += (code == Qt::Key_Down) - (code == Qt::Key_Up);
                next.second += (code == Qt::Key_Right) - (code == Qt::Key_Left);
            }
            const bool extend = key->modifiers().testFlag(Qt::ShiftModifier) && anchor != noCell;
            if (isValidCellIndex(next.first, next.second))
                changeSelection(extend ? rectangle(anchor, next) : ScheduleCells{next}, next, extend);
        }
        return true;
    }
    if (object != table->viewport() || (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease &&
        type != QEvent::MouseButtonDblClick && type != QEvent::MouseMove)) return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    const auto index = table->indexAt(mouse->position().toPoint());
    const ScheduleCell cell{index.row(), index.column()};
    if (type == QEvent::MouseMove)
    {
        if (mouse->buttons().testFlag(Qt::LeftButton) && scheduleReclickedCell.isValid() &&
            index != scheduleReclickedCell) scheduleReclickedCell = QPersistentModelIndex();
        if (dragStart == noCell || !(mouse->buttons() & Qt::LeftButton)) return false;
        if (index.isValid() && cell != selectionCursor && (cell != dragStart || selection.size() > 1))
            changeSelection(rectangle(dragStart, cell), cell, true);
        return true;
    }
    if (type == QEvent::MouseButtonRelease)
    {
        dragStart = noCell;
        if (mouse->button() == Qt::LeftButton && index.isValid() && index == scheduleReclickedCell)
            scheduleDeselectTimer->start(QApplication::doubleClickInterval());
        return true;
    }
    scheduleDeselectTimer->stop();
    scheduleReclickedCell = QPersistentModelIndex();
    dragStart = noCell;
    if (!index.isValid()) return true;
    table->setFocus(Qt::MouseFocusReason);
    if (mouse->button() == Qt::RightButton)
    {
        if (type == QEvent::MouseButtonPress && (selection.contains(cell) || changeSelection({cell}, cell)))
            showCellMenu(mouse->globalPosition().toPoint());
        return true;
    }
    if (mouse->button() != Qt::LeftButton) return true;
    if (type == QEvent::MouseButtonPress) rejectedPress = false;
    const auto mods = mouse->modifiers();
    if (type == QEvent::MouseButtonDblClick)
    {
        if (rejectedPress) return true;
        if (!mods && changeSelection({cell}, cell)) printSelectedCellGuidanceReport();
        return true;
    }
    if (mods & Qt::ShiftModifier)
    {
        changeSelection(anchor == noCell ? ScheduleCells{cell} : rectangle(anchor, cell), cell, true);
    }
    else if (mods & Qt::ControlModifier)
    {
        auto cells = selection;
        if (!cells.removeOne(cell)) cells.append(cell);
        changeSelection(cells, cell);
    }
    else
    {
        const bool repeat = !mods && selection == ScheduleCells{cell};
        if (changeSelection({cell}, cell))
        {
            dragStart = cell;
            if (repeat) scheduleReclickedCell = index;
        }
        else rejectedPress = true;
    }
    return true;
}

void MainWindow::copyCell() { editSelection(CellOperation::Copy); }
void MainWindow::cutCell() { editSelection(CellOperation::Cut); }
void MainWindow::clearCell() { editSelection(CellOperation::Clear); }
void MainWindow::pasteCell() { editSelection(CellOperation::Paste); }

// 入力中の授業と範囲操作を別々の候補にし、両方の検証後にまとめて公開する。
void MainWindow::editSelection(CellOperation operation)
{
    const bool copy = operation == CellOperation::Copy;
    const bool cut = operation == CellOperation::Cut;
    const bool paste = operation == CellOperation::Paste;
    if (editingRange || selection.isEmpty() || !currentWeek.monday.isValid() || (!copy && scheduleEditLocked)) return;
    QScopedValueRollback<bool> guard(editingRange, true);
    const auto cells = selection;
    for (const auto &[row, column] : cells) if (!isValidCellIndex(row, column)) return;
    ScheduleWeek input = currentWeek;
    if (scheduleEditorDirty && !scheduleEditLocked && cells.size() == 1)
    {
        const auto draft = scheduleLessonFromEditor();
        if (invalidatedScheduleDraft || (!lessonDataIsEmpty(draft) &&
            (draft.studentGrade.trimmed().isEmpty() || lessonDataIsIncomplete(draft.studentName, draft.subject))))
        {
            statusBar()->showMessage("学年・生徒・教科を入力してください", 3000);
            return;
        }
        mutableLesson(input, cells.first()) = draft;
    }
    QString token;
    QVector<LessonData> incoming;
    if (paste)
    {
        incoming = clipboardLessons(MaxStudentPerTeacher, &token);
        if (incoming.size() != cells.size())
        {
            statusBar()->showMessage("授業データの形式または選択件数が一致しません", 3000);
            return;
        }
    }
    ScheduleWeek candidate = input;
    QJsonArray outgoing;
    bool occupied = false;
    PendingScheduleCut tracking;
    QSet<ScheduleCell> affected;
    for (int i = 0; i < cells.size(); ++i)
    {
        const auto cell = cells.at(i);
        const auto &lesson = lessonAt(input, cell);
        occupied |= !lessonDataIsEmpty(lesson);
        if (copy || cut)
        {
            outgoing.append(QJsonDocument::fromJson(ScheduleWeekJson::encodeLesson(lesson)).object());
            if (cut && currentWeek.sentStudents.contains(lesson.studentGrade, lesson.studentName))
                tracking.notices.insert({lesson.studentGrade, lesson.studentName}, {});
        }
        if (copy) continue;
        mutableLesson(candidate, cell) = paste ? incoming.at(i) : LessonData{};
        affected.insert({periodIndexFromTableRow(cell.first), cell.second});
    }
    if (!occupied && !copy && !paste) return;

    // 全枠を置いた後の最小定員で判定する。既存の超過を消す操作は許す。
    if (paste)
    {
        for (const auto &[period, column] : std::as_const(affected))
        {
            const auto &old = input.columns.at(dayIndexFromColumn(column)).at(teacherIndexFromColumn(column)).lessons.at(period);
            const auto &next = candidate.columns.at(dayIndexFromColumn(column)).at(teacherIndexFromColumn(column)).lessons.at(period);
            const int limit = periodCapacity(next);
            const int previous = periodCapacity(old);
            for (int slot = limit; slot < next.size(); ++slot)
            {
                if (!lessonDataIsEmpty(next.at(slot)) && (slot < previous || !(next.at(slot) == old.at(slot))))
                {
                    statusBar()->showMessage(QString("%1行%2列が定員を超えるため貼り付けを中止しました")
                        .arg(tableRowOf(period, slot) + 1).arg(column + 1), 5000);
                    return;
                }
            }
        }
    }

    std::unique_ptr<QMimeData> mime;
    if (copy || cut)
    {
        QJsonObject root{{"format", "TimeTableLessons"}, {"version", 1}, {"cells", outgoing}};
        if (cut)
        {
            tracking.token = QUuid::createUuid().toString();
            tracking.cells = cells;
            root["cutToken"] = tracking.token;
        }
        const auto data = QJsonDocument(root).toJson(QJsonDocument::Compact);
        mime = std::make_unique<QMimeData>();
        mime->setData(lessonMime, data);
        mime->setText(QString::fromUtf8(cells.size() == 1 ? ScheduleWeekJson::encodeLesson(lessonAt(input, cells.first())) : data));
    }
    if (!saveLessonMemo()) return;
    if (mime)
    {
        const auto bytes = mime->data(lessonMime);
        auto *clipboard = QApplication::clipboard();
        clipboard->setMimeData(mime.release());
        if (!clipboard->mimeData() || clipboard->mimeData()->data(lessonMime) != bytes)
        {
            statusBar()->showMessage("クリップボードへ書き込めないため操作を中止しました", 5000);
            return;
        }
    }
    if (copy) pendingCut = {};
    commitSchedule(input, cells, cells);
    if (!scheduleEditLocked) scheduleEditorDirty = false;

    // 対応する全授業が同日・同時限の別列に移動した人だけを照合する。
    if (paste && !token.isEmpty() && pendingCut.token == token && pendingCut.cells.size() == cells.size())
    {
        tracking = pendingCut;
        for (int i = 0; i < cells.size(); ++i)
        {
            const auto from = tracking.cells.at(i);
            const auto to = cells.at(i);
            if (from.second == to.second || dayIndexFromColumn(from.second) != dayIndexFromColumn(to.second) ||
                periodIndexFromTableRow(from.first) != periodIndexFromTableRow(to.first))
                tracking.notices.remove({incoming.at(i).studentGrade, incoming.at(i).studentName});
        }
    }
    if (!tracking.notices.isEmpty())
    {
        const auto entries = cut ? currentWeek.entries() : candidate.entries();
        for (auto it = tracking.notices.begin(); it != tracking.notices.end();)
        {
            const auto &[grade, name] = it.key();
            auto lines = StudentSchedule::lines(entries, grade, name);
            lines.sort();
            if (cut) it.value() = lines;
            if (cut ? !currentWeek.sentStudents.contains(grade, name) : lines != it.value())
                it = tracking.notices.erase(it);
            else ++it;
        }
    }

    if (!copy) commitSchedule(candidate, cells, cells);
    if (cut) pendingCut = tracking;
    if (paste)
    {
        for (const auto &[grade, name] : tracking.notices.keys()) currentWeek.sentStudents.add(grade, name);
        pendingCut = {};
    }
    refreshScheduleCells(cells);
    if (!copy) loadScheduleEditor();
    else updateSameStudentHighlight();
}

// 一覧の表示文字列ではなく、登録データのキーをモデルの役割から照合する。
int MainWindow::personRow(const QString &name, const QString &grade) const
{
    if (name.trimmed().isEmpty()) return -1;
    const bool teacher = grade.isEmpty();
    auto *model = (teacher ? ui->teacherListView : ui->studentListView)->model();
    int result = -1;
    for (int row = 0; model && row < model->rowCount(); ++row)
    {
        const auto index = model->index(row, 0);
        const int group = index.data(Qt::UserRole).toInt();
        if (teacher)
        {
            if (group < 0 || group >= teachers.size() || teachers.at(group).name != name) continue;
        }
        else
        {
            const int student = index.data(Qt::UserRole + 1).toInt();
            if (group < 0 || group >= allStudents.size() || allStudents.at(group).Grade != grade ||
                student < 0 || student >= allStudents.at(group).students.size() ||
                allStudents.at(group).students.at(student).Name != name) continue;
        }
        if (result >= 0) return -1;
        result = row;
    }
    return result;
}

void MainWindow::showPerson(const QString &name, const QString &grade)
{
    if (!updateCell()) return;
    const int row = personRow(name, grade);
    if (row < 0) return;
    if (grade.isEmpty())
    {
        loadTeacher(row);
        if (loadedTeacherListRow == personRow(name) && loadedTeacher.name == name)
        {
            restoreTeacherSelection();
            activateMainTab(ui->teacherTab, "schedule teacher");
        }
    }
    else
    {
        loadStudent(row);
        if (loadedStudentGrade == grade && loadedStudent.Name == name && personRow(name, grade) >= 0)
        {
            restoreStudentSelection();
            activateMainTab(ui->studentTab, "schedule student");
        }
    }
}

void MainWindow::showCellMenu(const QPoint &position)
{
    QMenu menu(this);
    menu.addActions({ui->actionCutCell, ui->actionCopyCell, ui->actionPasteCell, ui->actionClearCell,
                     ui->actionUndo, ui->actionRedo});
    auto *direct = menu.addAction("指導報告書を印刷");
    direct->setEnabled(ui->actionSelectedCellGuidanceReport->isEnabled());
    menu.addAction(ui->actionSelectedCellGuidanceReport);
    const auto lesson = selection.size() == 1 ?
        (scheduleEditorDirty && !scheduleEditLocked ? scheduleLessonFromEditor() : selectedScheduleLesson()) : LessonData{};
    auto *info = menu.addAction("生徒情報を表示");
    info->setEnabled(!lesson.studentGrade.trimmed().isEmpty() && personRow(lesson.studentName, lesson.studentGrade) >= 0);
    auto *chosen = menu.exec(position);
    if (chosen == direct) printSelectedCellGuidanceReport();
    else if (chosen == info) showPerson(lesson.studentName, lesson.studentGrade);
}

void MainWindow::showTeacherMenu(int column, const QPoint &position)
{
    const int day = dayIndexFromColumn(column);
    const int index = teacherIndexFromColumn(column);
    const auto name = currentWeek.columns.at(day).at(index).teacherName.trimmed();
    const auto monday = currentWeek.monday;
    const ScheduleSnapshot original(currentWeek);
    const auto unchanged = [&] { return monday == currentWeek.monday && original.matches(currentWeek); };
    QMenu menu(this);
    auto *rename = menu.addAction("講師名の変更");
    auto *remove = menu.addAction("講師列を削除");
    rename->setEnabled(!scheduleEditLocked && monday.isValid());
    remove->setEnabled(rename->isEnabled());
    menu.addSeparator();
    auto *direct = menu.addAction("講師用予定表を印刷");
    auto *preview = menu.addAction("印刷をプレビュー");
    direct->setEnabled(!name.isEmpty() && monday.isValid() && DataIntegrity::calendarDayOffset(currentWeek.days.at(day)) >= 0);
    preview->setEnabled(direct->isEnabled());
    menu.addSeparator();
    auto *info = menu.addAction("講師情報を表示");
    info->setEnabled(personRow(name) >= 0);
    auto *chosen = menu.exec(position);
    if (!chosen || !unchanged()) return;
    if (chosen == rename)
    {
        QStringList names{QString()};
        for (const auto &teacher : std::as_const(teachers)) names.append(teacher.name);
        if (!names.contains(name)) names.append(name);
        bool ok = false;
        const auto value = QInputDialog::getItem(this, "講師名の変更", "講師", names, names.indexOf(name), false, &ok);
        if (ok && unchanged()) renameColumn(column, value);
    }
    else if (chosen == remove) removeColumn(column);
    else if (chosen == info) showPerson(name);
    else printTeacherColumn(column, chosen == preview);
}
