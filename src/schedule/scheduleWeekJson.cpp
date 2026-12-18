#include "scheduleWeekJson.h"

#include "../settings/scheduleCapacity.h"
#include "../shared/dataIntegrity.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

namespace
{
// 週保存とクリップボードは同じ授業キーと空欄を使う。
QJsonObject lessonObject(const LessonData &lesson)
{
    return {{"studentName", lesson.studentName}, {"studentGrade", lesson.studentGrade},
            {"subject", lesson.subject}, {"maxStudents", lesson.maxStudents}};
}

// 検証済みの授業から、現行名または旧形式の1人目を読む。
LessonData lessonData(const QJsonObject &object)
{
    const bool modern = object.contains("studentName");
    return {object.value(modern ? "studentName" : "student1Name").toString(),
            object.value(modern ? "studentGrade" : "student1Grade").toString(),
            object.value(modern ? "subject" : "student1Subject").toString(),
            object.value("maxStudents").toInt()};
}

// 見出しの前後に含まれる空白は既存ファイルと同じ扱いで取り除く。
QStringList headers(const QJsonArray &array)
{
    QStringList values;
    values.reserve(array.size());
    for (const QJsonValue &value : array) values.append(value.toString().trimmed());
    return values;
}
}

// 保存状態の文字列比較にも使うので、空の送信情報の省略とCompact形式を保つ。
QByteArray ScheduleWeekJson::encode(const ScheduleWeek &week)
{
    QJsonArray days;
    for (const auto &day : week.columns)
    {
        QJsonArray teachers;
        for (const auto &teacher : day)
        {
            QJsonArray periods;
            for (const auto &slot : teacher.lessons)
            {
                QJsonArray students;
                for (const auto &lesson : slot) students.append(lessonObject(lesson));
                periods.append(students);
            }
            teachers.append(QJsonObject{{"teacherName", teacher.teacherName}, {"lessons", periods}});
        }
        days.append(teachers);
    }

    QJsonObject root{{"version", DataIntegrity::ScheduleVersion}, {"monday", week.monday.toString("yyyy-MM-dd")},
        {"days", QJsonArray::fromStringList(week.days)}, {"periods", QJsonArray::fromStringList(week.periods)},
        {"schedule", days}};
    const QJsonObject sent = week.sentStudents.toJson();
    if (!sent.isEmpty()) root["sentStudents"] = sent;
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// 新旧形式から週を組み立て、枠数を超える内容がある場合は週全体の読込を失敗させる。
std::optional<ScheduleWeek> ScheduleWeekJson::decode(const QByteArray &json, int studentCapacity)
{
    if (studentCapacity < ScheduleCapacity::Minimum || studentCapacity > ScheduleCapacity::Maximum ||
        !DataIntegrity::validDocument(json, "schedule"))
        return std::nullopt;

    const QJsonObject root = QJsonDocument::fromJson(json).object();
    ScheduleWeek week;
    week.monday = QDate::fromString(root.value("monday").toString(), "yyyy-MM-dd");
    week.days = headers(root.value("days").toArray());
    week.periods = headers(root.value("periods").toArray());
    week.sentStudents = StudentSchedule::SentStudents::fromJson(root.value("sentStudents").toObject());
    for (const QJsonValue &day : root.value("schedule").toArray())
    {
        QVector<TeacherColumn> columns;
        for (const QJsonValue &value : day.toArray())
        {
            const QJsonObject object = value.toObject();
            TeacherColumn teacher;
            teacher.teacherName = object.value("teacherName").toString();
            for (const QJsonValue &period : object.value("lessons").toArray())
            {
                QVector<LessonData> lessons;
                if (period.isArray())
                {
                    for (const QJsonValue &item : period.toArray()) lessons.append(lessonData(item.toObject()));
                }
                else
                {
                    const QJsonObject legacy = period.toObject();
                    lessons.append(lessonData(legacy));
                    lessons.append({legacy.value("student2Name").toString(), legacy.value("student2Grade").toString(),
                                    legacy.value("student2Subject").toString(), 0});
                }
                // 名前・学年・教科が空でも、人数指定がある枠は保存内容として扱う。
                for (int i = studentCapacity; i < lessons.size(); ++i)
                    if (!lessonDataIsEmpty(lessons[i]) || lessons[i].maxStudents != 0) return std::nullopt;
                lessons.resize(studentCapacity);
                teacher.lessons.append(std::move(lessons));
            }
            columns.append(std::move(teacher));
        }
        week.columns.append(std::move(columns));
    }
    return week;
}

QByteArray ScheduleWeekJson::encodeLesson(const LessonData &lesson)
{
    return QJsonDocument(lessonObject(lesson)).toJson(QJsonDocument::Compact);
}

std::optional<LessonData> ScheduleWeekJson::decodeLesson(const QByteArray &json)
{
    const auto document = QJsonDocument::fromJson(json);
    if (!document.isObject() || !DataIntegrity::validLesson(document.object())) return std::nullopt;
    return lessonData(document.object());
}
