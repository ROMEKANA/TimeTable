#include "salaryCalculation.h"

#include <cstdio>
#include <cstdlib>

namespace
{
void check(bool passed, const char *message)
{
    if (passed) return;
    std::fprintf(stderr, "Salary calculation test: %s\n", message);
    std::exit(1);
}
}

int main()
{
    using namespace SalaryCalculation;
    const QDate date(2026, 9, 1);
    const LessonRecord one{date, "火", "1限", "T", "A", "高1", "数学", 1, 0, 0, 0};
    LessonRecord two = one;
    two.studentName = "B";
    two.studentIndex = 1;
    LessonRecord otherColumn = one;
    otherColumn.teacherIndex = 1;
    otherColumn.studentGrade = "中1";
    LessonRecord incomplete = one;
    incomplete.subject = " ";
    incomplete.periodIndex = 1;
    LessonRecord anotherTeacher = one;
    anotherTeacher.teacherName = "別の講師";
    LessonRecord outsideMonth = one;
    outsideMonth.date = date.addDays(-1);

    const auto days = summarizeMonth(date, "T", {{one, two, otherColumn, incomplete, anotherTeacher, outsideMonth}});
    check(days.size() == 30 && !days.contains(outsideMonth.date), "month includes all dates and excludes August");
    const auto first = days.value(date);
    check(first.oneOnTwoCount == 1 && first.oneOnOneCount == 1 && first.highSchoolAllowanceCount == 2,
          "group by teacher column and period and exclude incomplete and other teachers");
    const auto defaults = dailyDefaults(days, "T", 250);
    check(defaults.first().lessonCount == 2 && defaults.first().highSchoolStudentCount == 2 &&
          defaults.first().transportPay == 250 && defaults.at(1).transportPay == 0, "defaults count actual workdays");

    const TeacherPay::Rates rates{2000, 1000, 500, 250};
    const auto unadjusted = makeStatement(days, rates, "T", {}, {});
    check(unadjusted.grossPay == 4250 && unadjusted.netPay() == 4250, "unadjusted gross and net");
    const auto statement = makeStatement(days, rates, "T",
        {{"T", date, 0, 1, 10, 20}, {" T ", date, 9, 3, 300, 110},
         {"Other", date, 0, 9, 0, 0}, {"T", date.addDays(-1), 0, 9, 0, 0},
         {"T", date.addDays(1), 0, 0, 100, 20}},
        {200, -3, 18, 0, 2, 500});
    check(statement.days.value(date).total(rates) == 4910 && statement.grossPay == 5030,
          "last matching adjustments override allowances, including non-lesson days");
    check(statement.deductionTotal == 220 && statement.netPay() == 4810 &&
          statement.deductions.at(1) == 0, "exactly five nonnegative deductions");
    check(summarizeMonth(date, "T", {{one}, {one}}).value(date).oneOnOneCount == 2,
          "column identities are local to their week input");
}
