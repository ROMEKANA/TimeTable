#include "salaryCalculation.h"

#include <tuple>
#include <utility>

namespace SalaryCalculation
{
// 1日の授業、手当、調整額を、給与明細の小計へまとめる。
int Day::total(const TeacherPay::Rates &rates) const
{
    return oneOnTwoCount * rates.oneOnTwo +
           oneOnOneCount * rates.oneOnOne +
           highSchoolAllowanceCount * rates.highSchool +
           businessPay + transportPay;
}

// 1つの週の中で、日付・講師列・時限が一致する授業を1コマにまとめる。
Days summarizeMonth(const QDate &month, const QString &teacherName, const QVector<QVector<LessonRecord>> &weeks)
{
    const QDate first(month.year(), month.month(), 1);
    const QDate last(month.year(), month.month(), month.daysInMonth());
    Days days;
    for (QDate date = first; date.isValid() && date <= last; date = date.addDays(1))
        days.insert(date, {});

    for (const auto &entries : weeks)
    {
        QMap<std::tuple<QDate, int, int>, int> studentsBySlot;
        // 別の週ファイルの同じ列番号や、同名講師の別列は別コマになる。
        for (const auto &entry : entries)
        {
            if (entry.teacherName != teacherName || !days.contains(entry.date) ||
                lessonDataIsIncomplete(entry.studentName, entry.subject))
                continue;

            ++studentsBySlot[{entry.date, entry.teacherIndex, entry.periodIndex}];
            if (entry.studentGrade.contains("高")) ++days[entry.date].highSchoolAllowanceCount;
        }

        for (auto it = studentsBySlot.cbegin(); it != studentsBySlot.cend(); ++it)
        {
            Day &day = days[std::get<0>(it.key())];
            if (it.value() >= 2) ++day.oneOnTwoCount;
            else ++day.oneOnOneCount;
        }
    }
    return days;
}

// 日別入力を開いたときの業務給は0円で、交通費は勤務がある日だけ補う。
QVector<TeacherDailyPayData> dailyDefaults(const Days &days, const QString &teacherName, int transportRate)
{
    QVector<TeacherDailyPayData> result;
    result.reserve(days.size());
    for (auto it = days.cbegin(); it != days.cend(); ++it)
    {
        const Day &day = it.value();
        const int lessons = day.oneOnTwoCount + day.oneOnOneCount;
        result.append({teacherName, it.key(), lessons, day.highSchoolAllowanceCount, 0,
                       lessons > 0 ? transportRate : 0});
    }
    return result;
}

// 同じ講師・同じ日への調整は最後の入力を採用し、授業のコマ数は集計値を使う。
Statement makeStatement(Days days, const TeacherPay::Rates &rates, const QString &teacherName,
                        const QVector<TeacherDailyPayData> &dailyPays, const QVector<int> &deductions)
{
    Statement statement;
    statement.days = std::move(days);
    for (Day &day : statement.days)
        if (day.oneOnOneCount > 0 || day.oneOnTwoCount > 0 || day.highSchoolAllowanceCount > 0)
            day.transportPay = rates.transport;

    for (const auto &pay : dailyPays)
    {
        auto day = statement.days.find(pay.date);
        if (day == statement.days.end() || pay.teacherName.trimmed() != teacherName.trimmed()) continue;
        day->highSchoolAllowanceCount = pay.highSchoolStudentCount;
        day->businessPay = pay.businessPay;
        day->transportPay = pay.transportPay;
    }

    for (const Day &day : std::as_const(statement.days))
        statement.grossPay += day.total(rates);
    for (size_t i = 0; i < statement.deductions.size(); ++i)
    {
        statement.deductions[i] = qMax(0, deductions.value(i));
        statement.deductionTotal += statement.deductions[i];
    }
    return statement;
}
}
