#include "studentSchedule.h"

#include <QJsonArray>
#include <QTextStream>

namespace
{
    int checks = 0;
    int failures = 0;

    void check(bool passed, const char *name)
    {
        ++checks;
        if (passed) return;
        ++failures;
        QTextStream(stderr) << "FAIL: " << name << '\n';
    }
}

int main()
{
    using namespace StudentSchedule;
    const QDate start(2026, 12, 7);
    const QDate end(2026, 12, 13);
    const QList<QPair<QString, QString>> sections = {
        {"田中 太郎くん", "12/07 月 1限 数学"},
        {"田中　花子さん", "12/08 火 2限 英語"},
        {"山田 三郎くん", "12/09 水 3限 国語"}
    };

    const TextTemplate format{"{Y1}/{M1}/{D1}の週", "{NAME}\n{SCHEDULE}", "{M2}/{D2}まで"};
    check(format.render(sections, start, end) ==
              "2026/12/7の週\n\n田中 太郎くん\n12/07 月 1限 数学\n\n田中　花子さん\n12/08 火 2限 英語"
              "\n\n山田 三郎くん\n12/09 水 3限 国語\n\n12/13まで", "three student sections and one pair of shared lines");
    const TextTemplate bodyOnly{" ", "{NAME}\n{SCHEDULE}", {}};
    check(bodyOnly.render({sections.first()}, start, end) == "田中 太郎くん\n12/07 月 1限 数学", "blank shared lines leave no separators");
    check(bodyOnly.render({{"{D1}", "{NAME}"}}, start, end) == "{D1}\n{NAME}", "inserted values are not replaced again");
    check(format.render({}, start, end).isEmpty(), "no output without a student schedule");
    check(TextTemplate::fromSettings({}).render({sections.first()}, start, end) ==
              "お世話になっております\n\n田中 太郎くんの次回予定についてお知らせいたします。\n12/07 月 1限 数学"
              "\n\nにてお組みいたしました。 \n\nご確認のほどよろしくお願いします。", "default template preserves previous output");

    // 旧文面の区切り方や空白にかかわらず、単独出力をそのまま維持する。
    for (const QString &legacy : QStringList{"", "冒頭\n本文\n締め", "前置き\n\n本文\n\n締め", "前置き\n\n\n 本文 \n\n締め",
                                           "\n本文\n", "{NAME}へ\n\n本文\n\n{SCHEDULE}", "A\n\nB\n\n\n"})
    {
        QJsonObject settings{{"studentScheduleTemplate", legacy}};
        const TextTemplate migrated = TextTemplate::fromSettings(settings);
        QString expected = legacy;
        expected.replace("{NAME}", sections.first().first).replace("{SCHEDULE}", sections.first().second);
        check(migrated.render({sections.first()}, start, end) == expected, "legacy template output preserved");
        migrated.writeSettings(settings);
        check(!settings.contains("studentScheduleTemplate") &&
                  TextTemplate::fromSettings(settings).render({sections.first()}, start, end) == expected,
              "legacy migration survives saving settings");
    }

    SentStudents sent;
    sent.add("中2", "田中 太郎");
    sent.add("中1", "田中 太郎");
    sent.add("中1", "田中 太郎");
    sent.add("中1", "山田 三郎");
    sent.remove("中3", "田中 太郎");
    const QJsonObject saved = sent.toJson();
    check(saved.value("中1").toArray().size() == 2 && saved.value("中2").toArray().size() == 1,
          "sent students are grouped by grade without duplicates");
    sent.remove("中1", "田中 太郎");
    sent.add("中1", "田中 太郎");
    check(sent.toJson() == saved, "equivalent sent lists serialize identically");
    auto loaded = SentStudents::fromJson(saved);
    loaded.remove("中2", "田中 太郎");
    check(loaded.contains("中1", "田中 太郎") && !loaded.contains("中2", "田中 太郎"), "grade is part of student identity");
    check(!loaded.toJson().contains("中2") && SentStudents::fromJson({}).students().isEmpty(), "empty grades and legacy data");

    const LessonRecord math{start, "月曜日", "1限", "T1", "田中 太郎", "中1", "数学", 0, 0, 0, 0};
    LessonRecord english = math;
    english.subject = "英語";
    english.day = " 月 ";
    LessonRecord otherGrade = math;
    otherGrade.studentGrade = "中2";
    check(lines({english, math, otherGrade}, "中1", "田中 太郎", " ") ==
              QStringList{"12/07 月曜日 1限 英語", "12/07 月曜日 1限 数学"}, "weekday suffix and input order");
    check(lines({english, math, otherGrade}, "中1", "田中 太郎", "数学") ==
              QStringList{"12/07 月曜日 1限 数学"}, "exact subject and grade filter");
    check(changedRecipients({math, english, otherGrade}, {english, math, otherGrade}, loaded.students()).isEmpty(),
          "reordering does not change notification");
    check(changedRecipients({math, english, otherGrade}, {math, math, english, otherGrade}, sent.students()) ==
              QList<Student>{{"中1", "田中 太郎"}}, "duplicate counts change only the affected grade");

    check(surname(" 田中 太郎 ") == "田中" && surname("田中　花子") == "田中" && surname("田中　花子 子") == "田中",
          "first halfwidth or fullwidth space separates surname");
    check(surname("田中太郎").isEmpty() && surname("田中　").isEmpty(), "names without a separator are not inferred");
    QTextStream(stdout) << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
