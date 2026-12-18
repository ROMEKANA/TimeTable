#include "printText.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QRectF>

// 指定領域に収まるよう、設定に従って字の大きさを調整する。
void PrintText::draw(QPainter *painter, const Style &style, const QRectF &rect, const QString &text, int alignment, bool bold)
{
    const QFont previousFont = painter->font();
    QFont currentFont = previousFont;
    currentFont.setBold(bold);

    int pointSize =
        bold
            ? style.headerFontSize
            : style.fontSize;

    const bool autoShrinkText = style.autoShrink;

    while (true)
    {
        currentFont.setPointSize(pointSize);

        if (!autoShrinkText)
        {
            break;
        }

        QFontMetrics metrics(currentFont);
        const QRect textRect = metrics.boundingRect(
            rect.toRect(),
            alignment | Qt::TextWordWrap,
            text);

        if (textRect.width() <= rect.width() &&
            textRect.height() <= rect.height())
        {
            break;
        }

        --pointSize;

        if (pointSize < 5)
        {
            break;
        }
    }

    painter->setFont(currentFont);
    const QPen previousPen = painter->pen();
    painter->setPen(QPen(style.color));
    painter->drawText(
        rect,
        alignment | Qt::TextWordWrap,
        text);
    painter->setPen(previousPen);
    painter->setFont(previousFont);
}
