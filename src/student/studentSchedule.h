#ifndef STUDENTSCHEDULE_H
#define STUDENTSCHEDULE_H

#include "../schedule/lesson.h"

#include <QDate>
#include <QJsonObject>
#include <QMap>
#include <QStringList>

namespace StudentSchedule
{
    using Student = QPair<QString, QString>; // 学年と氏名の組み合わせで生徒を識別する。

    struct TextTemplate
    {
        QString introduction;
        QString student;
        QString closing;

        static TextTemplate fromSettings(const QJsonObject &settings);
        void writeSettings(QJsonObject &settings) const;
        QString render(const QList<QPair<QString, QString>> &studentSections,
                       const QDate &startDate, const QDate &endDate) const;
    };

    class SentStudents
    {
    public:
        bool contains(const QString &grade, const QString &name) const;
        void add(const QString &grade, const QString &name);
        void remove(const QString &grade, const QString &name);
        QList<Student> students() const;

        QJsonObject toJson() const;
        static SentStudents fromJson(const QJsonObject &object);

    private:
        QMap<QString, QStringList> byGrade;
    };

    QStringList lines(const QVector<LessonRecord> &entries, const QString &grade,
                      const QString &studentName, const QString &subjectName = {});
    QList<Student> changedRecipients(const QVector<LessonRecord> &before, const QVector<LessonRecord> &after,
                                     const QList<Student> &recipients);
    QString surname(const QString &name);
}

#endif
