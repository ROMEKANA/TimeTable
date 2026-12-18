#include "studentSchedule.h"

#include <QJsonArray>
#include <QRegularExpression>

namespace
{
    // 生徒によって内容が変わる行は、共通の冒頭文・締めへ移さない。
    bool isSharedLine(const QString &line)
    {
        return !line.trimmed().isEmpty() && !line.contains('\r') &&
               !line.contains("{NAME}") && !line.contains("{SCHEDULE}");
    }

    // 差し込んだ氏名・教科名に置換変数が含まれていても再置換しない。
    QString replaceMarkers(const QString &text, const QMap<QString, QString> &values)
    {
        static const QRegularExpression marker("\\{(NAME|SCHEDULE|Y1|M1|D1|Y2|M2|D2)\\}");
        auto matches = marker.globalMatch(text);
        QString result;
        qsizetype offset = 0;
        while (matches.hasNext())
        {
            const auto match = matches.next();
            result += text.mid(offset, match.capturedStart() - offset);
            const auto value = values.constFind(match.captured(1));
            result += value == values.cend() ? match.captured() : value.value();
            offset = match.capturedEnd();
        }
        result += text.mid(offset);
        return result;
    }
}

// 旧文面の先頭・末尾は、空行で区切られた共通行だけを移す。
StudentSchedule::TextTemplate StudentSchedule::TextTemplate::fromSettings(const QJsonObject &settings)
{
    if (settings.value("studentScheduleIntroduction").isString() ||
        settings.value("studentScheduleBody").isString() ||
        settings.value("studentScheduleClosing").isString())
    {
        return {settings.value("studentScheduleIntroduction").toString(),
                settings.value("studentScheduleBody").toString(),
                settings.value("studentScheduleClosing").toString()};
    }

    if (!settings.value("studentScheduleTemplate").isString())
    {
        return {"お世話になっております",
                "{NAME}の次回予定についてお知らせいたします。\n{SCHEDULE}\n\nにてお組みいたしました。 ",
                "ご確認のほどよろしくお願いします。"};
    }

    TextTemplate result;
    result.student = settings.value("studentScheduleTemplate").toString();
    const qsizetype firstBreak = result.student.indexOf('\n');
    if (firstBreak > 0 && firstBreak + 2 < result.student.size() &&
        result.student.at(firstBreak + 1) == '\n' && isSharedLine(result.student.left(firstBreak)))
    {
        result.introduction = result.student.left(firstBreak);
        result.student.remove(0, firstBreak + 2);
    }

    const qsizetype lastBreak = result.student.lastIndexOf('\n');
    if (lastBreak > 1 && result.student.at(lastBreak - 1) == '\n' &&
        isSharedLine(result.student.mid(lastBreak + 1)))
    {
        result.closing = result.student.mid(lastBreak + 1);
        result.student.truncate(lastBreak - 1);
    }
    return result;
}

// 設定は既存のマスターと同じく個別の文字列で保存する。
void StudentSchedule::TextTemplate::writeSettings(QJsonObject &settings) const
{
    settings["studentScheduleIntroduction"] = introduction;
    settings["studentScheduleBody"] = student;
    settings["studentScheduleClosing"] = closing;
    settings.remove("studentScheduleTemplate");
}

// 指定期間を全体に適用し、生徒名と授業一覧は生徒別の文面に適用する。
QString StudentSchedule::TextTemplate::render(const QList<QPair<QString, QString>> &studentSections,
                                             const QDate &startDate, const QDate &endDate) const
{
    if (studentSections.isEmpty()) return {};

    const QMap<QString, QString> dates = {
        {"Y1", QString::number(startDate.year())},
        {"M1", QString::number(startDate.month())},
        {"D1", QString::number(startDate.day())},
        {"Y2", QString::number(endDate.year())},
        {"M2", QString::number(endDate.month())},
        {"D2", QString::number(endDate.day())}
    };
    QStringList parts;
    if (!introduction.trimmed().isEmpty()) parts.append(replaceMarkers(introduction, dates));
    for (const auto &[name, schedule] : studentSections)
    {
        QMap<QString, QString> values = dates;
        values.insert("NAME", name);
        values.insert("SCHEDULE", schedule);
        const QString section = replaceMarkers(student, values);
        if (!section.isEmpty()) parts.append(section);
    }
    if (!closing.trimmed().isEmpty()) parts.append(replaceMarkers(closing, dates));
    return parts.join("\n\n");
}

bool StudentSchedule::SentStudents::contains(const QString &grade, const QString &name) const
{
    const auto group = byGrade.constFind(grade);
    return group != byGrade.cend() && group.value().contains(name);
}

void StudentSchedule::SentStudents::add(const QString &grade, const QString &name)
{
    if (grade.trimmed().isEmpty() || name.trimmed().isEmpty()) return;
    if (!contains(grade, name)) byGrade[grade].append(name);
}

void StudentSchedule::SentStudents::remove(const QString &grade, const QString &name)
{
    const auto group = byGrade.find(grade);
    if (group == byGrade.end()) return;
    group.value().removeAll(name);
    if (group.value().isEmpty()) byGrade.erase(group);
}

QList<StudentSchedule::Student> StudentSchedule::SentStudents::students() const
{
    QList<Student> result;
    for (auto group = byGrade.cbegin(); group != byGrade.cend(); ++group)
        for (const QString &name : group.value()) result.append({group.key(), name});
    return result;
}

QJsonObject StudentSchedule::SentStudents::toJson() const
{
    QJsonObject result;
    for (auto group = byGrade.cbegin(); group != byGrade.cend(); ++group)
    {
        QStringList names = group.value();
        names.sort();
        // 同じ生徒を解除してから再登録しても保存上の並びは変わらない。
        result[group.key()] = QJsonArray::fromStringList(names);
    }
    return result;
}

StudentSchedule::SentStudents StudentSchedule::SentStudents::fromJson(const QJsonObject &object)
{
    SentStudents result;
    for (auto group = object.constBegin(); group != object.constEnd(); ++group)
        for (const QJsonValue &value : group.value().toArray()) result.add(group.key(), value.toString());
    return result;
}

// 半角・全角のいずれかの空白で氏と名が分かれている場合だけ名字を得る。
QString StudentSchedule::surname(const QString &name)
{
    static const QRegularExpression separator("[ 　]");
    const QString fullName = name.trimmed();
    const qsizetype space = fullName.indexOf(separator);
    if (space < 1 || fullName.mid(space + 1).trimmed().isEmpty()) return {};
    return fullName.left(space);
}

// 指定された生徒・教科の授業を、通知で使う日付・時限・教科の行へ変換する。
QStringList StudentSchedule::lines(const QVector<LessonRecord> &entries, const QString &grade,
                                   const QString &studentName, const QString &subjectName)
{
    QStringList lines;

    for (const LessonRecord &entry : entries)
    {
        if (!entry.belongsToStudent(grade, studentName))
        {
            continue;
        }

        if (!subjectName.trimmed().isEmpty() &&
            entry.subject != subjectName)
        {
            continue;
        }

        lines << QString("%1 %2 %3 %4")
                     .arg(entry.date.toString("MM/dd"))
                     .arg(scheduleDayNameText(entry.day))
                     .arg(entry.period)
                     .arg(entry.subject.trimmed());
    }

    return lines;
}

// 表示順を除いた通知行と重複数で、送信済みを解除する生徒を求める。
QList<StudentSchedule::Student> StudentSchedule::changedRecipients(const QVector<LessonRecord> &before,
    const QVector<LessonRecord> &after, const QList<Student> &recipients)
{
    QList<Student> changed;
    for (const auto &[grade, name] : recipients)
    {
        QStringList oldLines = lines(before, grade, name);
        QStringList newLines = lines(after, grade, name);
        oldLines.sort();
        newLines.sort();
        if (oldLines != newLines) changed.append({grade, name});
    }
    return changed;
}
