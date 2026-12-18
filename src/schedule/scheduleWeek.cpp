#include "scheduleWeek.h"
#include "../shared/dataIntegrity.h"

// 指定した週の曜日と時限に従って、授業記録の一覧へ変換する。
QVector<LessonRecord> ScheduleWeek::entries() const
{
    QVector<LessonRecord> entries;

    for (int dayIndex = 0; dayIndex < columns.size(); ++dayIndex)
    {
        const QVector<TeacherColumn> &daySchedule = columns[dayIndex];
        const QDate date = monday.addDays(DataIntegrity::calendarDayOffset(days.value(dayIndex)));
        const QString day = days.value(dayIndex);

        for (int teacherIndex = 0; teacherIndex < daySchedule.size(); ++teacherIndex)
        {
            const TeacherColumn &teacher = daySchedule[teacherIndex];

            for (int periodIndex = 0;
                 periodIndex < teacher.lessons.size() &&
                 periodIndex < periods.size();
                 ++periodIndex)
            {
                const QVector<LessonData> &periodLessons = teacher.lessons[periodIndex];

                for (int studentIndex = 0; studentIndex < periodLessons.size(); ++studentIndex)
                {
                    const LessonData &lesson = periodLessons[studentIndex];

                    if (lessonDataIsEmpty(lesson))
                    {
                        continue;
                    }

                    LessonRecord entry;
                    entry.date = date;
                    entry.day = day;
                    entry.period = periods.value(periodIndex);
                    entry.teacherName = teacher.teacherName;
                    entry.studentName = lesson.studentName;
                    entry.studentGrade = lesson.studentGrade;
                    entry.subject = lesson.subject;
                    entry.dayIndex = dayIndex;
                    entry.teacherIndex = teacherIndex;
                    entry.periodIndex = periodIndex;
                    entry.studentIndex = studentIndex;

                    entries.append(entry);
                }
            }
        }
    }

    return entries;
}
