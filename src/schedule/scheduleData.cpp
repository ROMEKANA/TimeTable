#include "mainwindow.h"
#include "scheduleWeekJson.h"

#include <QStatusBar>

// 講師列の授業枠を現在の時限数と最大生徒数で初期化する
void MainWindow::initializeTeacherLessons(TeacherColumn &teacher)
{
    teacher.lessons.clear();
    teacher.lessons.resize(currentWeek.periods.size());

    for (QVector<LessonData> &periodLessons : teacher.lessons)
    {
        periodLessons.resize(MaxStudentPerTeacher);
    }

    normalizeTeacherLessonMaxStudents(teacher);
}

// 講師列に保存された最大生徒数を有効範囲へ補正する
void MainWindow::normalizeTeacherLessonMaxStudents(TeacherColumn &teacher)
{
    for (QVector<LessonData> &periodLessons : teacher.lessons)
    {
        for (LessonData &lesson : periodLessons)
        {
            if (lessonDataIsEmpty(lesson))
            {
                lesson.maxStudents = 0;
                continue;
            }

            if (lesson.maxStudents < 0)
            {
                lesson.maxStudents = 0;
            }

            if (lesson.maxStudents > 0)
            {
                lesson.maxStudents =
                    qBound(1, lesson.maxStudents, MaxStudentPerTeacher);
            }
        }
    }
}

// 曜日ごとに空の講師列を持つ時間割を初期化する
void MainWindow::initializeTable()
{
    currentWeek.columns.clear();
    currentWeek.sentStudents = {};

    for (int dayIndex = 0; dayIndex < currentWeek.days.size(); ++dayIndex)
    {
        TeacherColumn emptyColumn;
        initializeTeacherLessons(emptyColumn);
        currentWeek.columns.append(QVector<TeacherColumn>{emptyColumn});
    }

    scheduleBaseline = scheduleToJson();
    clearCellEditHistory();
}

// 時間割テーブルに必要な総行数を返す
int MainWindow::tableRowCount() const
{
    return currentWeek.periods.size() * MaxStudentPerTeacher;
}

// テーブル行から時限インデックスを求める
int MainWindow::periodIndexFromTableRow(int tableRow) const
{
    if (tableRow < 0 || MaxStudentPerTeacher <= 0)
    {
        return -1;
    }

    return tableRow / MaxStudentPerTeacher;
}

// テーブル行からコマ内の生徒インデックスを求める
int MainWindow::studentIndexFromTableRow(int tableRow) const
{
    if (tableRow < 0 || MaxStudentPerTeacher <= 0)
    {
        return -1;
    }

    return tableRow % MaxStudentPerTeacher;
}

// 時限と生徒のインデックスからテーブル行を求める
int MainWindow::tableRowOf(int periodIndex, int studentIndex) const
{
    if (periodIndex < 0 || periodIndex >= currentWeek.periods.size() ||
        studentIndex < 0 || studentIndex >= MaxStudentPerTeacher)
    {
        return -1;
    }

    return periodIndex * MaxStudentPerTeacher + studentIndex;
}

// 指定した授業枠に設定された最大生徒数を返す
int MainWindow::lessonMaxStudentsAt(
    int dayIndex,
    int teacherIndex,
    int periodIndex) const
{
    if (dayIndex < 0 || dayIndex >= currentWeek.columns.size() ||
        teacherIndex < 0 || teacherIndex >= currentWeek.columns[dayIndex].size() ||
        periodIndex < 0 || periodIndex >= currentWeek.periods.size())
    {
        return MaxStudentPerTeacher;
    }

    const TeacherColumn &teacher = currentWeek.columns[dayIndex][teacherIndex];

    if (periodIndex >= teacher.lessons.size())
    {
        return MaxStudentPerTeacher;
    }

    int maxStudents = MaxStudentPerTeacher;

    for (const LessonData &lesson : teacher.lessons[periodIndex])
    {
        if (!lessonDataIsEmpty(lesson) && lesson.maxStudents > 0)
        {
            maxStudents = qMin(
                maxStudents,
                qBound(1, lesson.maxStudents, MaxStudentPerTeacher));
        }
    }

    return maxStudents;
}

// 指定した曜日の先頭列を返す
int MainWindow::firstColumnOfDay(int dayIndex) const
{
    int column = 0;

    for (int i = 0; i < dayIndex && i < currentWeek.columns.size(); ++i)
    {
        column += currentWeek.columns[i].size();
    }

    return column;
}

// 指定した曜日の講師列数を返す
int MainWindow::columnCountOfDay(int dayIndex) const
{
    if (dayIndex < 0 || dayIndex >= currentWeek.columns.size())
    {
        return 0;
    }

    return currentWeek.columns[dayIndex].size();
}

// テーブル列から曜日インデックスを求める
int MainWindow::dayIndexFromColumn(int column) const
{
    int firstColumn = 0;

    for (int dayIndex = 0; dayIndex < currentWeek.columns.size(); ++dayIndex)
    {
        const int count = currentWeek.columns[dayIndex].size();

        if (column >= firstColumn && column < firstColumn + count)
        {
            return dayIndex;
        }

        firstColumn += count;
    }

    return -1;
}

// テーブル列から曜日内の講師インデックスを求める
int MainWindow::teacherIndexFromColumn(int column) const
{
    const int dayIndex = dayIndexFromColumn(column);

    if (dayIndex < 0)
    {
        return -1;
    }

    return column - firstColumnOfDay(dayIndex);
}

// 授業データからセル表示用の文字列を作る
QString MainWindow::cellTextFromData(const LessonData &lesson) const
{
    QStringList lines;

    const QString info = QString("%1 %2")
                             .arg(lesson.studentGrade.trimmed(), lesson.subject.trimmed())
                             .trimmed();

    if (!info.isEmpty())
    {
        lines << info;
    }

    if (!lesson.studentName.trimmed().isEmpty())
    {
        lines << lesson.studentName.trimmed();
    }

    return lines.join('\n');
}

// 現在の時間割を授業記録の一覧に変換する
QVector<LessonRecord> MainWindow::scheduleEntries() const
{
    return currentWeek.entries();
}

// 未送信の生徒しかいない場合は、変更前後の比較を省く。
QVector<LessonRecord> MainWindow::sentStudentScheduleEntries() const
{
    return currentWeek.sentStudents.students().isEmpty() ? QVector<LessonRecord>() : scheduleEntries();
}

// 日付・時限・教科の組み合わせと件数で、通知した授業の増減を比較する。
void MainWindow::clearChangedStudentSchedules(const QVector<LessonRecord> &before)
{
    const auto recipients = currentWeek.sentStudents.students();
    if (recipients.isEmpty()) return;

    const auto changed = StudentSchedule::changedRecipients(before, scheduleEntries(), recipients);
    for (const auto &[grade, name] : changed) currentWeek.sentStudents.remove(grade, name);
}

// 指定セルの授業データをクリップボード用JSONへ変換する
QString MainWindow::lessonToJson(int row, int column) const
{
    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const int periodIndex = periodIndexFromTableRow(row);
    const int studentIndex = studentIndexFromTableRow(row);

    if (dayIndex < 0 || teacherIndex < 0 ||
        periodIndex < 0 || studentIndex < 0)
    {
        return QString();
    }

    if (periodIndex >= currentWeek.columns[dayIndex][teacherIndex].lessons.size() ||
        studentIndex >= currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex].size())
    {
        return QString();
    }

    return QString::fromUtf8(ScheduleWeekJson::encodeLesson(
        currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex][studentIndex]));
}
