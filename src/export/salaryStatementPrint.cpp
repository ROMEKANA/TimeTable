#include "salaryStatementPrint.h"

#include <QLocale>
#include <QPageLayout>
#include <QPainter>
#include <QPrinter>
#include <QRectF>

namespace
{
    // 金額を日本語ロケールの桁区切り表記に変換する
    QString moneyText(int amount)
    {
        return QLocale(QLocale::Japanese, QLocale::Japan).toString(amount);
    }
}

// 給与の集計済みデータを1か月分の用紙に配置する。
void SalaryStatementPrint::render(QPrinter *printer, QPainter &painter, const QString &teacherName, const QDate &month,
    const SalaryCalculation::Rates &rates, const SalaryCalculation::Statement &statement, const PrintText::Style &style)
{
    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(
        50 * scale,
        45 * scale,
        -50 * scale,
        -45 * scale);
    const QDate monthStart(month.year(), month.month(), 1);
    const QDate monthEnd(month.year(), month.month(), month.daysInMonth());

    auto drawBoxText = [&painter, &style](
                           const QRectF &rect,
                           const QString &text,
                           int alignment,
                           bool bold = false)
    {
        painter.drawRect(rect);
        PrintText::draw(
            &painter, style,
            rect.adjusted(3, 1, -3, -1),
            text,
            alignment,
            bold);
    };

    PrintText::draw(
        &painter, style,
        QRectF(area.left(), area.top(), area.width() * 0.35, 42 * scale),
        QString("%1年 %2月分").arg(month.year()).arg(month.month()),
        Qt::AlignCenter,
        true);
    PrintText::draw(
        &painter, style,
        QRectF(area.left() + area.width() * 0.35, area.top(), area.width() * 0.65, 42 * scale),
        "給与支払明細書",
        Qt::AlignCenter,
        true);

    const qreal infoTop = area.top() + 44 * scale;
    PrintText::draw(
        &painter, style,
        QRectF(area.left(), infoTop, area.width() * 0.5, 24 * scale),
        QString("給与計算期間　%1　～　%2")
            .arg(monthStart.toString("yyyy年M月d日"))
            .arg(monthEnd.toString("yyyy年M月d日")),
        Qt::AlignLeft | Qt::AlignVCenter);
    PrintText::draw(
        &painter, style,
        QRectF(area.left(), infoTop + 26 * scale, area.width() * 0.5, 24 * scale),
        "片倉町駅前教室",
        Qt::AlignLeft | Qt::AlignVCenter);
    PrintText::draw(
        &painter, style,
        QRectF(area.left() + area.width() * 0.55, infoTop + 26 * scale, area.width() * 0.45, 24 * scale),
        QString("講師　%1").arg(teacherName),
        Qt::AlignLeft | Qt::AlignVCenter);

    const qreal tableTop = area.top() + 100 * scale;
    const qreal rowHeight = 20 * scale;
    const QVector<qreal> widths = {
        82 * scale,
        54 * scale,
        58 * scale,
        54 * scale,
        58 * scale,
        74 * scale,
        74 * scale,
        74 * scale,
        96 * scale};
    QStringList headers = {
        "勤務日",
        "1:2授業",
        "コマ給",
        "1:1授業",
        "コマ給",
        "高校生手当",
        "業務給",
        "交通費",
        "小計"};

    qreal x = area.left();

    for (int i = 0; i < headers.size(); ++i)
    {
        drawBoxText(
            QRectF(x, tableTop, widths[i], rowHeight),
            headers[i],
            Qt::AlignCenter,
            true);
        x += widths[i];
    }

    qreal y = tableTop + rowHeight;

    for (int dayIndex = 1; dayIndex <= month.daysInMonth(); ++dayIndex)
    {
        const QDate currentDay(month.year(), month.month(), dayIndex);
        const auto summary = statement.days.value(currentDay);
        const int subtotal = summary.total(rates);
        QStringList row = {
            currentDay.toString("M月d日"),
            summary.oneOnTwoCount > 0 ? QString::number(summary.oneOnTwoCount) : QString(),
            summary.oneOnTwoCount > 0 ? QString::number(rates.oneOnTwo) : QString(),
            summary.oneOnOneCount > 0 ? QString::number(summary.oneOnOneCount) : QString(),
            summary.oneOnOneCount > 0 ? QString::number(rates.oneOnOne) : QString(),
            summary.highSchoolAllowanceCount > 0
                ? QString::number(summary.highSchoolAllowanceCount * rates.highSchool)
                : QString(),
            summary.businessPay > 0 ? QString::number(summary.businessPay) : QString(),
            summary.transportPay > 0 ? QString::number(summary.transportPay) : QString(),
            subtotal > 0 ? moneyText(subtotal) : QString("-")};

        x = area.left();

        for (int i = 0; i < row.size(); ++i)
        {
            drawBoxText(
                QRectF(x, y, widths[i], rowHeight),
                row[i],
                i == 0 ? Qt::AlignCenter : Qt::AlignRight | Qt::AlignVCenter);
            x += widths[i];
        }

        y += rowHeight;
    }

    const QRectF totalLabel(area.left() + 420 * scale, y + 8 * scale, 100 * scale, 24 * scale);
    const QRectF totalBox(area.left() + 520 * scale, y + 8 * scale, 128 * scale, 24 * scale);
    PrintText::draw(
        &painter, style,
        totalLabel,
        "支給額合計",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        totalBox,
        QString("￥ %1").arg(moneyText(statement.grossPay)),
        Qt::AlignRight | Qt::AlignVCenter,
        true);

    y += 56 * scale;
    PrintText::draw(
        &painter, style,
        QRectF(area.left(), y, area.width(), 24 * scale),
        "控除",
        Qt::AlignLeft | Qt::AlignVCenter);

    QStringList deductionHeaders = {
        "住民税", "所得税", "厚生年金", "健康保険", "雇用保険"};
    x = area.left();

    for (int i = 0; i < deductionHeaders.size(); ++i)
    {
        const int deduction = statement.deductions[i];

        drawBoxText(QRectF(x, y + 26 * scale, 96 * scale, rowHeight), deductionHeaders[i], Qt::AlignCenter);
        drawBoxText(QRectF(x, y + 26 * scale + rowHeight, 96 * scale, rowHeight), moneyText(deduction), Qt::AlignCenter);
        x += 96 * scale;
    }

    const QRectF deductionTotalLabel(area.left() + 420 * scale, y + 58 * scale, 100 * scale, 24 * scale);
    const QRectF deductionTotalBox(area.left() + 520 * scale, y + 58 * scale, 128 * scale, 24 * scale);
    PrintText::draw(
        &painter, style,
        deductionTotalLabel,
        "控除額合計",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        deductionTotalBox,
        statement.deductionTotal > 0
            ? QString("￥ %1").arg(moneyText(statement.deductionTotal))
            : QString("￥ -"),
        Qt::AlignRight | Qt::AlignVCenter,
        true);

    const QRectF payLabel(area.left() + 360 * scale, area.bottom() - 50 * scale, 120 * scale, 36 * scale);
    const QRectF payBox(area.left() + 490 * scale, area.bottom() - 58 * scale, 160 * scale, 46 * scale);
    PrintText::draw(
        &painter, style,
        payLabel,
        "差引支給額",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        payBox,
        QString("￥ %1").arg(moneyText(statement.netPay())),
        Qt::AlignRight | Qt::AlignVCenter,
        true);
}
