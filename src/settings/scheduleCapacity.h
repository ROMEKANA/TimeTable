#ifndef SCHEDULECAPACITY_H
#define SCHEDULECAPACITY_H

namespace ScheduleCapacity
{
    // 1コマの生徒枠数は、時間割の行構成と週データの読込に使う。
    inline constexpr const char *Key = "MaxStudentPerTeacher";
    inline constexpr int Default = 2;
    inline constexpr int Minimum = 1;
    inline constexpr int Maximum = 20;
}

#endif
