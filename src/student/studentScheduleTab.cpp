#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QItemSelectionModel>
#include <QScopedValueRollback>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardItemModel>

#include <algorithm>

namespace
{
    constexpr int studentKeyRole = Qt::UserRole + 2;

    StudentSchedule::Student studentAt(const QModelIndex &index)
    {
        return index.data(studentKeyRole).value<StudentSchedule::Student>();
    }

    bool isSent(const QModelIndex &index)
    {
        return index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }
}

// 一覧の選択を送信状態の操作と自動出力につなぐ。
void MainWindow::setupStudentScheduleTab()
{
    auto *view = ui->studentScheduleListView;
    view->setModel(new QStandardItemModel(view));
    auto *selection = view->selectionModel();

    connect(selection, &QItemSelectionModel::selectionChanged, this,
            [this, selection](const QItemSelection &selected)
    {
        if (updatingStudentScheduleSelection) return;
        QScopedValueRollback<bool> updating(updatingStudentScheduleSelection, true);
        const QModelIndexList added = selected.indexes();
        const QModelIndex current = selection->currentIndex();
        const QModelIndex anchor = added.contains(current) ? current : added.value(0);
        if (anchor.isValid())
        {
            // Ctrl・Shiftで別の送信状態に進んだときは、今回選んだ側の生徒を残す。
            QItemSelection opposite;
            for (const QModelIndex &index : selection->selectedIndexes())
                if (isSent(index) != isSent(anchor)) opposite.select(index, index);
            selection->select(opposite, QItemSelectionModel::Deselect);
        }

        updateStudentScheduleSelectionUi();
        auto indexes = selection->selectedIndexes();
        if (indexes.isEmpty() || isSent(indexes.first())) return;

        // 選んだ順によらず、一覧と同じ学年・氏名順に出力する。
        std::sort(indexes.begin(), indexes.end(), [](const QModelIndex &a, const QModelIndex &b)
        {
            return a.row() < b.row();
        });
        QList<StudentSchedule::Student> students;
        for (const QModelIndex &index : indexes) students.append(studentAt(index));
        const QString text = studentScheduleTextForEntries(scheduleEntries(), students, {},
                                                           currentWeek.monday, currentWeek.monday.addDays(6));
        if (!text.isEmpty()) showStudentScheduleOutput(text, ui->studentScheduleTabOutputTextEdit);
    });

    connect(ui->studentScheduleSentButton, &QPushButton::clicked,
            this, &MainWindow::toggleSelectedStudentSchedulesSent);
    connect(ui->mainTabWidget, &QTabWidget::currentChanged, this, [this]
    {
        if (ui->mainTabWidget->currentWidget() != ui->studentScheduleTab) return;
        const bool updated = updateCell();
        logTabEvent(updated ? "student-schedule updateCell ok" : "student-schedule updateCell failed");
        if (!updated) return;
        renderStudentScheduleList();
    });
    renderStudentScheduleList();
}

// 表示中の週の授業有無と送信状態を登録生徒の一覧に反映する。
void MainWindow::renderStudentScheduleList()
{
    auto *view = ui->studentScheduleListView;
    auto *model = qobject_cast<QStandardItemModel *>(view->model());
    if (model == nullptr || ui->mainTabWidget->currentWidget() != ui->studentScheduleTab) return;

    auto *selection = view->selectionModel();
    const QSignalBlocker blockSelection(selection);
    const bool validWeek = currentWeek.monday.isValid();
    const QString path = validWeek ? currentSchedulePath() : QString();
    QSet<StudentSchedule::Student> previouslySelected;
    StudentSchedule::Student previousCurrent;
    if (studentScheduleListMonday == currentWeek.monday && studentScheduleListPath == path)
    {
        for (const QModelIndex &index : selection->selectedIndexes())
            previouslySelected.insert(studentAt(index));
        previousCurrent = studentAt(selection->currentIndex());
    }

    studentScheduleListMonday = currentWeek.monday;
    studentScheduleListPath = path;
    ui->studentScheduleWeekLabel->setText(validWeek
        ? QString("%1 ～ %2").arg(currentWeek.monday.toString("yyyy年M月d日"), currentWeek.monday.addDays(6).toString("M月d日"))
        : QString("時間割が開かれていません"));
    const auto entries = validWeek ? scheduleEntries() : QVector<LessonRecord>();
    QSet<StudentSchedule::Student> studentsWithLessons;
    for (const LessonRecord &entry : entries)
        studentsWithLessons.insert({entry.studentGrade, entry.studentName});

    populateStudentList(*model);
    QModelIndex current;
    QModelIndexList restore;
    for (int row = 0; row < model->rowCount(); ++row)
    {
        auto *item = model->item(row);
        const auto &group = allStudents.at(item->data(Qt::UserRole).toInt());
        const auto &name = group.students.at(item->data(Qt::UserRole + 1).toInt()).Name;
        const StudentSchedule::Student student{group.Grade, name};
        const bool hasLessons = studentsWithLessons.contains(student);
        item->setData(QVariant::fromValue(student), studentKeyRole);
        item->setCheckState(hasLessons && currentWeek.sentStudents.contains(group.Grade, name) ? Qt::Checked : Qt::Unchecked);
        // CheckStateRole で表示し、既定のフラグのままチェック欄からの直接変更を禁止する。
        item->setEnabled(hasLessons);
        item->setSelectable(hasLessons);

        if (!hasLessons) continue;
        if (student == previousCurrent) current = item->index();
        if (previouslySelected.contains(student)) restore.append(item->index());
    }
    const QModelIndex anchor = restore.contains(current) ? current : restore.value(0);
    for (const QModelIndex &index : restore)
        if (isSent(index) == isSent(anchor)) selection->select(index, QItemSelectionModel::Select);
    if (current.isValid()) selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    updateStudentScheduleSelectionUi();
}

// 選択中の生徒と同じ名字だけを強調し、送信状態に応じた操作を表示する。
void MainWindow::updateStudentScheduleSelectionUi()
{
    auto *view = ui->studentScheduleListView;
    const auto *selection = view->selectionModel();
    const auto selected = selection->selectedIndexes();
    auto *button = ui->studentScheduleSentButton;
    button->setEnabled(!selected.isEmpty());
    button->setText(!selected.isEmpty() && isSent(selected.first()) ? "送信解除" : "送信完了");

    QSet<QString> surnames;
    for (const QModelIndex &index : selected)
    {
        const QString surname = StudentSchedule::surname(studentAt(index).second);
        if (!surname.isEmpty()) surnames.insert(surname);
    }
    const QBrush highlight{QColor(studentScheduleSurnameColor)};
    auto *model = view->model();
    for (int row = 0; row < model->rowCount(); ++row)
    {
        const QModelIndex index = model->index(row, 0);
        const bool match = !selection->isSelected(index) &&
                           surnames.contains(StudentSchedule::surname(studentAt(index).second));
        model->setData(index, match ? QVariant::fromValue(highlight) : QVariant(), Qt::BackgroundRole);
    }
}

// 選択を保ったまま、同じ状態の生徒をまとめて送信済みまたは未送信にする。
void MainWindow::toggleSelectedStudentSchedulesSent()
{
    auto *view = ui->studentScheduleListView;
    const auto selected = view->selectionModel()->selectedIndexes();
    if (selected.isEmpty()) return;

    const bool markSent = !isSent(selected.first());
    for (const QModelIndex &index : selected)
    {
        const auto [grade, name] = studentAt(index);
        pendingCut.notices.remove({grade, name});
        if (markSent) currentWeek.sentStudents.add(grade, name);
        else currentWeek.sentStudents.remove(grade, name);
        view->model()->setData(index, markSent ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
    }
    updateStudentScheduleSelectionUi();
}
