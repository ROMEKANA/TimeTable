#ifndef LESSON_H
#define LESSON_H

#include <QDate>
#include <QString>
#include <QVector>

struct LessonData
{
    QString studentName;
    QString studentGrade;
    QString subject;
    int maxStudents = 0;

    bool operator==(const LessonData &other) const
    {
        return studentName == other.studentName && studentGrade == other.studentGrade &&
               subject == other.subject && maxStudents == other.maxStudents;
    }
};

struct LessonRecord
{
    QDate date;
    QString day;
    QString period;
    QString teacherName;
    QString studentName;
    QString studentGrade;
    QString subject;
    int dayIndex;
    int teacherIndex;
    int periodIndex;
    int studentIndex;

    // 学年と氏名の両方で生徒を照合する
    bool belongsToStudent(const QString &grade, const QString &name) const
    {
        return studentGrade == grade && studentName == name;
    }
};

// 曜日名の末尾に必要なら「曜日」を補う
inline QString scheduleDayNameText(const QString &day)
{
    const QString trimmed = day.trimmed();

    if (trimmed.isEmpty() || trimmed.endsWith("曜日"))
    {
        return trimmed;
    }

    return trimmed + "曜日";
}

// 授業に必要な生徒名または教科が空か確認する
inline bool lessonDataIsIncomplete(const QString &studentName, const QString &subject)
{
    return studentName.trimmed().isEmpty() ||
           subject.trimmed().isEmpty();
}

// 授業データに入力内容がないか確認する
inline bool lessonDataIsEmpty(const LessonData &lesson)
{
    return lesson.studentName.trimmed().isEmpty() &&
           lesson.studentGrade.trimmed().isEmpty() &&
           lesson.subject.trimmed().isEmpty();
}

#endif
