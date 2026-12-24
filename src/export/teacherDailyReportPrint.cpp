#include "teacherDailyReportPrint.h"
#include "../schedule/lesson.h"

#include <QFont>
#include <QFontMetrics>
#include <QPageLayout>
#include <QPainter>
#include <QPen>
#include <QPrinter>
#include <QRectF>

// 日別授業一覧をページに配置し、出欠欄と日別合計を描く。
bool TeacherDailyReportPrint::render(QPrinter *printer, QPainter &painter, const Report &report, const Layout &layout)
{
    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(60 * scale, 60 * scale, -60 * scale, -60 * scale);
    const auto &blocks = report.blocks;
    const int blocksPerPage = qBound(1, layout.blocksPerPage, 20);
    const int bodyFontSize = qBound(5, layout.bodyFontSize, 24);

    auto setFont = [&painter](bool bold, int pointSize)
    {
        QFont font = painter.font();
        font.setBold(bold);
        font.setPointSize(pointSize);
        painter.setFont(font);
    };

    auto drawText = [&](const QRectF &rect, const QString &text, int alignment, bool bold = false)
    {
        const QFont previousFont = painter.font();
        const QPen previousPen = painter.pen();
        setFont(bold, bold ? bodyFontSize + 2 : bodyFontSize);
        painter.setPen(Qt::black);
        painter.drawText(
            rect.adjusted(4 * scale, 2 * scale, -4 * scale, -2 * scale),
            alignment | Qt::TextWordWrap,
            text);
        painter.setFont(previousFont);
        painter.setPen(previousPen);
    };

    auto drawPageHeader = [&]()
    {
        const QString dayText =
            scheduleDayNameText(QStringList{"月", "火", "水", "木", "金", "土", "日"}.value(report.date.dayOfWeek() - 1));
        drawText(
            QRectF(area.left(), area.top(), area.width(), 50 * scale),
            QString("%1 授業予定　%2")
                .arg(report.teacherName)
                .arg(QString("%1（%2）").arg(report.date.toString("yyyy/MM/dd"), dayText)),
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
    };

    auto drawStudentSlot =
        [&](const QRectF &rect, const std::optional<Student> &entry)
    {
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(rect);

        const qreal attendanceWidth = 190 * scale;
        const QRectF infoRect(
            rect.left(),
            rect.top(),
            rect.width() - attendanceWidth,
            rect.height());
        const QRectF attendanceRect(
            infoRect.right(),
            rect.top(),
            attendanceWidth,
            rect.height());
        painter.drawLine(
            QPointF(attendanceRect.left(), attendanceRect.top()),
            QPointF(attendanceRect.left(), attendanceRect.bottom()));

        const QString blank = "　　　";
        const QString gradeText = entry && !entry->grade.isEmpty() ? entry->grade : blank;
        const QString studentText = entry && !entry->name.isEmpty() ? entry->name : blank;
        const QString subjectText = entry && !entry->subject.isEmpty() ? entry->subject : blank;

        const QString profileText =
            layout.oneLessonPerLine
                ? QString("%1\n%2\n%3").arg(gradeText, studentText, subjectText)
                : QString("%1　%2　%3").arg(gradeText, studentText, subjectText);

        drawText(
            infoRect,
            profileText,
            Qt::AlignCenter);

        if (entry)
        {
            drawText(
                attendanceRect,
                QString("出席・遅刻（　　）分・欠席\n%1\n生徒メモ：%2\n授業メモ：%3")
                    .arg(entry->nextText)
                    .arg(entry->studentMemo)
                    .arg(entry->lessonMemo),
                Qt::AlignLeft | Qt::AlignTop);
            return;
        }

        drawText(
            attendanceRect,
            "出席・遅刻（　　）分・欠席",
            Qt::AlignLeft | Qt::AlignTop);
    };

    auto drawBlock = [&](const QRectF &blockRect, const Block &block)
    {
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(blockRect);

        const qreal periodWidth = 115 * scale;
        const QRectF periodRect(
            blockRect.left(),
            blockRect.top(),
            periodWidth,
            blockRect.height());
        painter.drawLine(
            QPointF(periodRect.right(), blockRect.top()),
            QPointF(periodRect.right(), blockRect.bottom()));
        drawText(
            periodRect,
            block.period,
            Qt::AlignCenter,
            true);

        const QRectF contentRect =
            blockRect.adjusted(periodWidth, 0, 0, 0);
        const int slotCount = block.students.size();

        if (layout.oneLessonPerLine)
        {
            const qreal slotWidth = contentRect.width() / slotCount;

            for (int i = 0; i < slotCount; ++i)
            {
                const QRectF slot(
                    contentRect.left() + slotWidth * i,
                    contentRect.top(),
                    i == slotCount - 1
                        ? contentRect.right() - (contentRect.left() + slotWidth * i)
                        : slotWidth,
                    contentRect.height());
                    drawStudentSlot(slot, block.students.at(i));
            }

            return;
        }

        const qreal slotHeight = contentRect.height() / slotCount;

        for (int i = 0; i < slotCount; ++i)
        {
            const QRectF slot(
                contentRect.left(),
                contentRect.top() + slotHeight * i,
                contentRect.width(),
                i == slotCount - 1
                    ? contentRect.bottom() - (contentRect.top() + slotHeight * i)
                    : slotHeight);
            drawStudentSlot(slot, block.students.at(i));
        }
    };

    auto drawFooter = [&](qreal y)
    {
        const qreal footerHeight = 126 * scale;
        const QRectF footer(area.left(), y, area.width(), footerHeight);
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(footer);

        const qreal summaryWidth = 230 * scale;
        const QRectF summaryRect(
            footer.right() - summaryWidth,
            footer.top(),
            summaryWidth,
            footer.height());
        const QRectF workRect(
            footer.left(),
            footer.top(),
            footer.width() - summaryWidth,
            footer.height());

        painter.drawLine(
            QPointF(summaryRect.left(), summaryRect.top()),
            QPointF(summaryRect.left(), summaryRect.bottom()));

        drawText(
            QRectF(workRect.left(), workRect.top(), workRect.width(), workRect.height() / 2.0),
            "交通費：通常・なし・変更あり（　　　　　　　）",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        drawText(
            QRectF(workRect.left(), workRect.top() + workRect.height() / 2.0, workRect.width(), workRect.height() / 2.0),
            "その他業務：",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        drawText(
            summaryRect,
            QString("1：1のコマ数：%1\n1：2のコマ数：%2\n高校生人数：%3")
                .arg(report.oneOnOneBlockCount)
                .arg(report.oneOnTwoBlockCount)
                .arg(report.highSchoolStudentCount),
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
    };

    drawPageHeader();

    if (blocks.isEmpty())
    {
        drawText(
            QRectF(area.left(), area.top() + 42 * scale, area.width(), 80 * scale),
            "今日の授業は見つかりませんでした。",
            Qt::AlignCenter);
        drawFooter(area.bottom() - 126 * scale);
        return true;
    }

    const qreal headerHeight = 42 * scale;
    const qreal gap = 8 * scale;
    const qreal footerHeight = 132 * scale;
    const qreal blockHeight =
        (area.height() - headerHeight - gap * (blocksPerPage - 1) - footerHeight) /
        blocksPerPage;
    qreal y = area.top() + headerHeight;
    int blockOnPage = 0;

    for (int i = 0; i < blocks.size(); ++i)
    {
        if (blockOnPage >= blocksPerPage)
        {
            if (!printer->newPage()) return false;
            drawPageHeader();
            y = area.top() + headerHeight;
            blockOnPage = 0;
        }

        drawBlock(QRectF(area.left(), y, area.width(), blockHeight), blocks[i]);
        y += blockHeight + gap;
        ++blockOnPage;
    }

    if (y + footerHeight > area.bottom())
    {
        if (!printer->newPage()) return false;
        drawPageHeader();
        y = area.top() + headerHeight;
    }

    drawFooter(y);
    return true;
}
