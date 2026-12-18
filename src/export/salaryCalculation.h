#ifndef SALARYCALCULATION_H
#define SALARYCALCULATION_H

#include "../schedule/lesson.h"

#include <QMap>
#include <array>

struct TeacherDailyPayData
{
    QString teacherName;
    QDate date;
    int lessonCount = 0;
    int highSchoolStudentCount = 0;
    int businessPay = 0;
    int transportPay = 0;
};

namespace SalaryCalculation
{
    struct Rates
    {
        int oneOnTwo = 0;
        int oneOnOne = 0;
        int highSchool = 0;
        int transport = 0;
    };

    struct Day
    {
        int oneOnTwoCount = 0;
        int oneOnOneCount = 0;
        int highSchoolAllowanceCount = 0;
        int businessPay = 0;
        int transportPay = 0;

        int total(const Rates &rates) const;
    };

    using Days = QMap<QDate, Day>;

    struct Statement
    {
        Days days;
        std::array<int, 5> deductions{};
        int grossPay = 0;
        int deductionTotal = 0;

        int netPay() const { return grossPay - deductionTotal; }
    };

    Days summarizeMonth(const QDate &month, const QString &teacherName, const QVector<QVector<LessonRecord>> &weeks);
    QVector<TeacherDailyPayData> dailyDefaults(const Days &days, const QString &teacherName, int transportRate);
    Statement makeStatement(Days days, const Rates &rates, const QString &teacherName,
                            const QVector<TeacherDailyPayData> &dailyPays, const QVector<int> &deductions);
}

#endif
