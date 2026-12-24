#ifndef TEACHERDAILYREPORTPRINT_H
#define TEACHERDAILYREPORTPRINT_H

#include <QDate>
#include <QString>
#include <QVector>
#include <optional>

class QPainter;
class QPrinter;

namespace TeacherDailyReportPrint
{
    struct Student
    {
        QString grade;
        QString name;
        QString subject;
        QString nextText;
        QString studentMemo;
        QString lessonMemo;
    };

    struct Block
    {
        QString period;
        QVector<std::optional<Student>> students;
    };

    struct Report
    {
        QString teacherName;
        QDate date;
        QVector<Block> blocks;
        int oneOnOneBlockCount = 0;
        int oneOnTwoBlockCount = 0;
        int highSchoolStudentCount = 0;
    };

    struct Layout
    {
        int blocksPerPage;
        int bodyFontSize;
        bool oneLessonPerLine;
    };

    bool render(QPrinter *printer, QPainter &painter, const Report &report, const Layout &layout);
}

#endif
