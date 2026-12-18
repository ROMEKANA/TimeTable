#ifndef PRINTTEXT_H
#define PRINTTEXT_H

#include <QColor>

class QPainter;
class QRectF;
class QString;

namespace PrintText
{
    struct Style
    {
        int fontSize;
        int headerFontSize;
        bool autoShrink;
        QColor color;
    };

    void draw(QPainter *painter, const Style &style, const QRectF &rect,
              const QString &text, int alignment, bool bold = false);
}

#endif
