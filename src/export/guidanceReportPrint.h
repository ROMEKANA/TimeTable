#ifndef GUIDANCEREPORTPRINT_H
#define GUIDANCEREPORTPRINT_H

#include <QStringList>

class QPrinter;

namespace GuidanceReportPrint
{
    struct Input
    {
        QString grade;
        QString studentName;
        QString subjectName;
        QStringList materialNames;
    };

    struct Style
    {
        int titleFontSize;
        int infoFontSize;
        int boldFontSize;
        int textFontSize;
        int outerLineWidth;
        int lineWidth;
        int gridLineWidth;
        QString titleColor;
        QString infoColor;
        QString boldTextColor;
        QString textColor;
        QString outerLineColor;
        QString lineColor;
        QString gridLineColor;
    };

    bool renderPages(QPrinter *printer, const QVector<Input> &pages, const Style &style);
    bool render(QPrinter *printer, const Input &input, const Style &style);
}

#endif
