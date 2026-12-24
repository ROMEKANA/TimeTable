#include "guidanceReportPrint.h"

#include <QFont>
#include <QFontMetrics>
#include <QPageLayout>
#include <QPainter>
#include <QPen>
#include <QPrinter>
#include <QRectF>

#include <numeric>

namespace
{
    // 指定数の全角空白を返す
    QString reportBlankText(int count)
    {
        return QString(count, QChar(0x3000));
    }

    // 入力が空なら指定数の全角空白に置き換える
    QString reportFieldText(const QString &text, int blankCount)
    {
        return text.trimmed().isEmpty()
                   ? reportBlankText(blankCount)
                   : text;
    }
}

// 見出しと記入欄を、選択した値から1ページの様式へ描画する。
namespace GuidanceReportPrint
{
// ページごとの描画状態をジョブに持ち越さない。
static void renderPage(QPrinter *printer, QPainter &painter, const Input &input, const Style &style)
{
    painter.setRenderHint(QPainter::Antialiasing, false);

    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(
        38 * scale,
        32 * scale,
        -38 * scale,
        -32 * scale);

    auto reportColor = [](const QString &colorName, const QColor &fallback) -> QColor
    {
        const QColor color(colorName);
        return color.isValid() ? color : fallback;
    };

    auto reportPen = [scale](const QColor &color, int width) -> QPen
    {
        QPen pen(color);

        if (width <= 0)
        {
            pen.setStyle(Qt::NoPen);
            return pen;
        }

        pen.setWidthF(width * scale);
        return pen;
    };

    const QColor titleTextColor =
        reportColor(style.titleColor, Qt::black);
    const QColor infoTextColor =
        reportColor(style.infoColor, Qt::black);
    const QColor boldTextColor =
        reportColor(style.boldTextColor, Qt::black);
    const QColor normalTextColor =
        reportColor(style.textColor, Qt::black);
    const QPen outerPen =
        reportPen(reportColor(style.outerLineColor, Qt::black), style.outerLineWidth);
    const QPen normalPen =
        reportPen(reportColor(style.lineColor, Qt::black), style.lineWidth);
    const QPen lightPen =
        reportPen(reportColor(style.gridLineColor, QColor(205, 205, 205)), style.gridLineWidth);

    auto setFont = [&painter](bool bold, int pointSize)
    {
        QFont font = painter.font();
        font.setBold(bold);
        font.setPointSize(pointSize);
        painter.setFont(font);
    };

    auto drawText = [&](
                        const QRectF &rect,
                        const QString &text,
                        int alignment,
                        bool bold = false,
                        int pointSize = 0,
                        const QColor &textColor = QColor())
    {
        const QFont previousFont = painter.font();
        const QPen previousPen = painter.pen();
        const int effectivePointSize =
            pointSize > 0
                ? pointSize
                : (bold ? style.boldFontSize : style.textFontSize);
        const QColor effectiveColor =
            textColor.isValid()
                ? textColor
                : (bold ? boldTextColor : normalTextColor);

        setFont(bold, effectivePointSize);
        painter.setPen(effectiveColor);
        painter.drawText(rect.adjusted(3 * scale, 1 * scale, -3 * scale, -1 * scale), alignment | Qt::TextWordWrap, text);
        painter.setFont(previousFont);
        painter.setPen(previousPen);
    };

    auto drawBox = [&](const QRectF &rect, const QString &text = QString(), int alignment = Qt::AlignLeft | Qt::AlignVCenter, bool bold = false)
    {
        painter.setPen(normalPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect);

        if (!text.isEmpty())
        {
            drawText(rect, text, alignment, bold);
        }
    };

    auto drawSquareGrid = [&](const QRectF &rect, int columns, int rows)
    {
        if (columns <= 0 || rows <= 0)
        {
            return;
        }

        const qreal cellSize = qMin(rect.width() / columns, rect.height() / rows);
        const qreal gridWidth = cellSize * columns;
        const qreal gridHeight = cellSize * rows;
        const QRectF gridRect(
            rect.left() + (rect.width() - gridWidth) / 2.0,
            rect.top() + (rect.height() - gridHeight) / 2.0,
            gridWidth,
            gridHeight);

        painter.save();
        painter.setPen(lightPen);

        for (int column = 1; column < columns; ++column)
        {
            const qreal x = gridRect.left() + cellSize * column;
            painter.drawLine(QPointF(x, gridRect.top()), QPointF(x, gridRect.bottom()));
        }

        for (int row = 1; row < rows; ++row)
        {
            const qreal y = gridRect.top() + cellSize * row;
            painter.drawLine(QPointF(gridRect.left(), y), QPointF(gridRect.right(), y));
        }

        painter.restore();
    };

    auto drawHeaderRow = [&](const QRectF &rect, const QStringList &headers, const QVector<qreal> &weights)
    {
        const qreal totalWeight = std::accumulate(weights.cbegin(), weights.cend(), 0.0);
        qreal x = rect.left();

        for (int i = 0; i < headers.size(); ++i)
        {
            const qreal width =
                i == headers.size() - 1
                    ? rect.right() - x
                    : rect.width() * weights.value(i, 1.0) / totalWeight;
            drawBox(QRectF(x, rect.top(), width, rect.height()), headers[i], Qt::AlignCenter, true);
            x += width;
        }
    };

    auto drawTableRow = [&](
                            const QRectF &rect,
                            const QStringList &texts,
                            const QVector<qreal> &weights,
                            bool bold,
                            bool cross,
                            bool centerFirstColumn = false)
    {
        const qreal totalWeight = std::accumulate(weights.cbegin(), weights.cend(), 0.0);
        qreal x = rect.left();

        for (int i = 0; i < texts.size(); ++i)
        {
            const qreal width =
                i == texts.size() - 1
                    ? rect.right() - x
                    : rect.width() * weights.value(i, 1.0) / totalWeight;
            const QRectF cell(x, rect.top(), width, rect.height());

            if (cross)
            {
                drawSquareGrid(cell, 2, 2);
            }

            const bool leftAligned =
                (i == 0 && !centerFirstColumn) ||
                texts[i].startsWith("得点：") ||
                texts[i].startsWith("講師名");
            drawBox(
                cell,
                texts[i],
                leftAligned ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter,
                bold);
            x += width;
        }
    };

    auto drawAssignmentRow = [&](const QRectF &rect, const QVector<qreal> &weights)
    {
        const qreal totalWeight = std::accumulate(weights.cbegin(), weights.cend(), 0.0);
        const QVector<int> gridColumns = {4, 8, 12};
        qreal x = rect.left();

        for (int i = 0; i < weights.size(); ++i)
        {
            const qreal width =
                i == weights.size() - 1
                    ? rect.right() - x
                    : rect.width() * weights.value(i, 1.0) / totalWeight;
            const QRectF cell(x, rect.top(), width, rect.height());
            drawSquareGrid(cell, gridColumns.value(i, 4), 2);
            drawBox(cell);
            x += width;
        }
    };

    auto drawInputBlock = [&](const QRectF &blockRect)
    {
        painter.setPen(outerPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(blockRect);

        const qreal padding = 7 * scale;
        const QRectF inner = blockRect.adjusted(padding, padding, -padding, -padding);
        const qreal sectionLabelHeight = 20 * scale;
        const qreal sidePadding = 5 * scale;
        const qreal inputRowHeight =
            qMax(20 * scale, (inner.height() - sectionLabelHeight - sidePadding * 2.0) / 14.0);
        const qreal topRowHeight = inputRowHeight;
        const qreal nextRowHeight = inputRowHeight;
        const qreal top = inner.top();
        const qreal bottom = inner.bottom();

        const qreal bodyTop = top;
        const qreal nextTop = bottom - nextRowHeight;
        const QRectF body(inner.left(), bodyTop, inner.width(), nextTop - bodyTop);
        const qreal halfWidth = body.width() / 2.0;
        const QRectF leftBox(body.left(), body.top(), halfWidth, body.height());
        const QRectF rightBox(leftBox.right(), body.top(), body.right() - leftBox.right(), body.height());

        painter.setPen(normalPen);
        painter.drawRect(leftBox);
        painter.drawRect(rightBox);

        const QRectF left = leftBox.adjusted(sidePadding, sidePadding, -sidePadding, -sidePadding);
        const QRectF right = rightBox.adjusted(sidePadding, sidePadding, -sidePadding, -sidePadding);

        const QVector<qreal> leftTopWeights = {1.0, 1.0};
        const QVector<qreal> rightTopWeights = {6.0, 6.0};
        drawTableRow(
            QRectF(left.left(), left.top(), left.width(), topRowHeight),
            {"ㅤㅤ月　　　日（　　　）", "：　　　～　　　："},
            leftTopWeights,
            false,
            false,
            true);
        drawTableRow(
            QRectF(right.left(), right.top(), right.width(), topRowHeight),
            {"出席 ・ 遅刻（　　）分", "講師名：      "},
            rightTopWeights,
            false,
            false,
            true);

        qreal y = left.top();
        y += topRowHeight;
        const qreal unitHeight = inputRowHeight;
        drawBox(QRectF(left.left(), y, left.width(), unitHeight), "単元名：        ");
        y += unitHeight;

        const qreal materialTableHeight = inputRowHeight * 4.0;
        const qreal materialRowHeight = materialTableHeight / 4.0;
        const QVector<qreal> materialWeights = {1.0, 1.0};
        drawHeaderRow(
            QRectF(left.left(), y, left.width(), materialRowHeight),
            {"教材名", "ページ・問題番号"},
            materialWeights);
        y += materialRowHeight;

        for (int i = 0; i < 3; ++i)
        {
            drawTableRow(
                QRectF(left.left(), y, left.width(), materialRowHeight),
                {input.materialNames.value(i), ""},
                materialWeights,
                false,
                false,
                true);
            y += materialRowHeight;
        }

        drawText(
            QRectF(left.left(), y, left.width(), sectionLabelHeight),
            "宿題実施状況",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        y += sectionLabelHeight;

        const QRectF homeworkStatusRect(
            left.left(),
            y,
            left.width(),
            inputRowHeight * 7.0);
        const qreal evaluationGap = 3 * scale;
        const qreal homeworkStatusRowHeight =
            (homeworkStatusRect.height() - evaluationGap) / 7.0;
        const QVector<qreal> homeworkStatusWeights = {3.0, 7.0};
        const QStringList homeworkLabels = {
            "宿題項目",
            "",
            "",
            "テスト"};
        const QStringList homeworkValues = {
            "評価",
            "１　・　２　・　３　・　４　・　５",
            "１　・　２　・　３　・　４　・　５",
            "得点：　　/　　 内容："};
        const QStringList evaluationLabels = {
            "問題正答率",
            "理解度",
            "集中度"};
        const QStringList evaluationValues = {
            "１　・　２　・　３　・　４　・　５",
            "１　・　２　・　３　・　４　・　５",
            "１　・　２　・　３　・　４　・　５"};

        for (int i = 0; i < homeworkLabels.size(); ++i)
        {
            drawTableRow(
                QRectF(homeworkStatusRect.left(), homeworkStatusRect.top() + homeworkStatusRowHeight * i, homeworkStatusRect.width(), homeworkStatusRowHeight),
                {homeworkLabels[i], homeworkValues[i]},
                homeworkStatusWeights,
                i == 0,
                false,
                true);
        }

        const qreal evaluationTop =
            homeworkStatusRect.top() +
            homeworkStatusRowHeight * homeworkLabels.size() +
            evaluationGap;

        for (int i = 0; i < evaluationLabels.size(); ++i)
        {
            drawTableRow(
                QRectF(
                    homeworkStatusRect.left(),
                    evaluationTop + homeworkStatusRowHeight * i,
                    homeworkStatusRect.width(),
                    homeworkStatusRowHeight),
                {evaluationLabels[i], evaluationValues[i]},
                homeworkStatusWeights,
                false,
                false,
                true);
        }

        y = right.top();
        y += topRowHeight;
        drawText(
            QRectF(right.left(), y, right.width(), sectionLabelHeight),
            "宿題",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        y += sectionLabelHeight;

        const qreal rightRowHeight =
            (right.height() - topRowHeight - sectionLabelHeight * 2.0) / 13.0;
        const qreal assignmentRowHeight = rightRowHeight;
        const QVector<qreal> assignmentWeights = {2.0, 4.0, 6.0};
        drawHeaderRow(
            QRectF(right.left(), y, right.width(), assignmentRowHeight),
            {"", "教材名", "ページ・問題番号"},
            assignmentWeights);
        y += assignmentRowHeight;

        for (int i = 0; i < 8; ++i)
        {
            drawAssignmentRow(
                QRectF(right.left(), y, right.width(), assignmentRowHeight),
                assignmentWeights);
            y += assignmentRowHeight;
        }

        drawText(
            QRectF(right.left(), y, right.width(), sectionLabelHeight),
            "ご家庭への連絡",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        y += sectionLabelHeight;

        const qreal messageRowHeight = rightRowHeight;

        for (int i = 0; i < 4; ++i)
        {
            const QRectF row(right.left(), y + messageRowHeight * i, right.width(), messageRowHeight);
            const int columns = qMax(1, qRound(row.width() / (row.height() / 2.0)));
            drawSquareGrid(row, columns, 2);
            drawBox(row);
        }

        const QRectF nextRow(inner.left(), nextTop, inner.width(), nextRowHeight);
        drawBox(nextRow, "次回予定： 　　  月  　　  日　（　　　）  　　　  ： 　　  ～       教科： 　　　　　   ");
    };

    const qreal titleHeight = 28 * scale;
    const qreal infoHeight = 36 * scale;
    const qreal headerGap = 6 * scale;
    const qreal blockGap = 10 * scale;

    drawText(
        QRectF(area.left(), area.top(), area.width(), titleHeight),
        "指導報告書",
        Qt::AlignLeft | Qt::AlignVCenter,
        true,
        style.titleFontSize,
        titleTextColor);

    const QString reportGrade = reportFieldText(input.grade, 2);
    const QString reportStudentName = reportFieldText(input.studentName, 6);
    const QString reportSubject = reportFieldText(input.subjectName, 2);

    drawText(
        QRectF(area.left(), area.top() + titleHeight, area.width(), infoHeight),
        QString("学年　%1　　　氏名　%2　　　教科　%3ㅤ")
            .arg(reportGrade)
            .arg(reportStudentName)
            .arg(reportSubject),
        Qt::AlignRight | Qt::AlignVCenter,
        true,
        style.infoFontSize,
        infoTextColor);

    const qreal blockTop = area.top() + titleHeight + infoHeight + headerGap;
    const qreal blockHeight = (area.bottom() - blockTop - blockGap) / 2.0;

    drawInputBlock(QRectF(area.left(), blockTop, area.width(), blockHeight));
    drawInputBlock(QRectF(area.left(), blockTop + blockHeight + blockGap, area.width(), blockHeight));
}

bool renderPages(QPrinter *printer, const QVector<Input> &pages, const Style &style)
{
    if (!printer || !printer->isValid() || pages.isEmpty()) return false;
    QPainter painter;
    if (!painter.begin(printer)) return false;
    for (int i = 0; i < pages.size(); ++i)
    {
        if ((i && !printer->newPage()) || printer->printerState() == QPrinter::Error ||
            printer->printerState() == QPrinter::Aborted)
        {
            printer->abort();
            painter.end();
            return false;
        }
        painter.save();
        renderPage(printer, painter, pages.at(i), style);
        painter.restore();
    }
    return painter.end() && printer->printerState() != QPrinter::Error && printer->printerState() != QPrinter::Aborted;
}

bool render(QPrinter *printer, const Input &input, const Style &style)
{
    return renderPages(printer, {input}, style);
}
}
