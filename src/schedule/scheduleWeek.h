#ifndef SCHEDULEWEEK_H
#define SCHEDULEWEEK_H

#include "lesson.h"
#include "../student/studentSchedule.h"

struct TeacherColumn
{
    QString teacherName;
    QVector<QVector<LessonData>> lessons;

    bool operator==(const TeacherColumn &other) const
    {
        return teacherName == other.teacherName && lessons == other.lessons;
    }
};

// 1週間で同時に読み込む、曜日・時限の見出しと授業・送信済み情報。
struct ScheduleWeek
{
    QDate monday;
    QStringList days;
    QStringList periods;
    QVector<QVector<TeacherColumn>> columns;
    StudentSchedule::SentStudents sentStudents;

    QVector<LessonRecord> entries() const;
};

#endif
