#include "scheduleWeekJson.h"

#include <cstdio>
#include <cstdlib>

namespace
{
void check(bool passed, const char *message)
{
    if (passed) return;
    std::fprintf(stderr, "Schedule week test: %s\n", message);
    std::exit(1);
}
}

int main()
{
    using namespace ScheduleWeekJson;
    const QByteArray legacy = R"({"version":1,"monday":"2026-09-07","days":["月"],"periods":["1限 "],
        "schedule":[[{"teacherName":"T","lessons":[{"student1Name":"A","student1Grade":"中1","student1Subject":"数学",
        "student2Name":"B","student2Grade":"中2","student2Subject":"理科","maxStudents":1,"memo":"旧形式"}]}]]})";
    auto week = decode(legacy, 3);
    check(week && week->monday == QDate(2026, 9, 7) && week->days == QStringList{"月"} &&
          week->periods == QStringList{"1限"}, "legacy week headers and trimming");
    const auto lessons = week->columns.at(0).at(0).lessons.at(0);
    check(lessons.size() == 3 && lessons.at(0).studentName == "A" && lessons.at(0).maxStudents == 1 &&
          lessons.at(1).studentName == "B" && lessons.at(1).subject == "理科" && lessons.at(1).maxStudents == 0 &&
          lessons.at(2).studentName.isEmpty(), "legacy second slot, first slot capacity and padding");
    check(!decode(legacy, 1), "overflow with student data is rejected");

    const QByteArray encoded = encode(*week);
    check(encoded == R"({"days":["月"],"monday":"2026-09-07","periods":["1限"],"schedule":[[{"lessons":[[{"maxStudents":1,"studentGrade":"中1","studentName":"A","subject":"数学"},{"maxStudents":0,"studentGrade":"中2","studentName":"B","subject":"理科"},{"maxStudents":0,"studentGrade":"","studentName":"","subject":""}]],"teacherName":"T"}]],"version":5})",
          "compact version 5 bytes omit empty sent state and old memos");
    const auto smaller = decode(encoded, 2);
    check(smaller && smaller->columns.at(0).at(0).lessons.at(0).size() == 2, "extra empty slots can be trimmed");
    week->columns[0][0].lessons[0][2].maxStudents = 1;
    check(!decode(encode(*week), 2), "capacity-only overflow is protected");
    week->columns[0][0].lessons[0][2].maxStudents = 0;

    week->days = {"木"};
    week->sentStudents.add("中1", "A");
    const auto roundTrip = decode(encode(*week), 3);
    check(roundTrip && encode(*roundTrip) == encode(*week) &&
          roundTrip->sentStudents.contains("中1", "A"), "sparse current headers and sent status round trip");
    const auto entries = roundTrip->entries();
    check(entries.size() == 2 && entries.first().date == QDate(2026, 9, 10) &&
          entries.first().day == "木" && entries.last().studentIndex == 1, "calendar offset and lesson order");

    QByteArray future = encoded;
    future.replace("\"version\":5", "\"version\":6");
    check(!decode(future, 2) && !decode("{}", 2) && !decode(encoded, 0),
          "unknown version, missing weekly fields and invalid capacity are rejected");
    const auto clipboard = decodeLesson(R"({"student1Name":"A","student1Grade":"中1","student1Subject":"数学","memo":"旧"})");
    check(clipboard && encodeLesson(*clipboard) ==
          R"({"maxStudents":0,"studentGrade":"中1","studentName":"A","subject":"数学"})" &&
          !decodeLesson(R"({"studentName":"A"})"), "legacy and invalid clipboard input");
}
