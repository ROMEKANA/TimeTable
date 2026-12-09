#include "studentListPrint.h"

#include <QFontMetricsF>
#include <QPageLayout>
#include <QPainter>
#include <QPrinter>

namespace StudentListPrint
{
namespace
{
constexpr qreal unitsPerInch = 720; // 1 pt を10描画単位として文字サイズの丸めを避ける
constexpr qreal unitsPerMm = unitsPerInch / 25.4;
constexpr qreal minimumBlankColumnMm = 12;

// 罫線の外縁まで指定余白の内側に収める。
QSizeF tableSizeMm(const Settings &settings)
{
    const QSizeF paper = QPageSize(QPageSize::A4).size(QPageSize::Millimeter);
    const qreal lineWidthMm = settings.lineWidthPt * 25.4 / 72;
    return paper - QSizeF(settings.leftMarginMm + settings.rightMarginMm + lineWidthMm,
                          settings.topMarginMm + settings.bottomMarginMm + lineWidthMm);
}

// 日本語フォントの行送りと上下の空きを見込んだ、文字が読める行の高さ。
qreal minimumRowHeightMm(const Settings &settings)
{
    return settings.fontPointSize * 1.5 * 25.4 / 72 + 1;
}

qreal headerHeightMm(const Settings &settings)
{
    return qMax(8.0, minimumRowHeightMm(settings));
}

qreal blankWidthMm(const Settings &settings)
{
    return tableSizeMm(settings).width() - settings.gradeWidthMm - settings.nameWidthMm - settings.schoolWidthMm;
}

qreal rowHeightMm(const Settings &settings)
{
    return (tableSizeMm(settings).height() - headerHeightMm(settings)) / settings.rowsPerPage;
}

// 残りの幅に収まる文字を1行で描き、長い氏名などは末尾を省略する。
void drawCellText(QPainter &painter, const QFontMetricsF &metrics, const QRectF &cell, QString text, Qt::Alignment alignment)
{
    const QRectF content = cell.adjusted(unitsPerMm, 0, -unitsPerMm, 0);
    text.replace('\r', ' ');
    text.replace('\n', ' ');

    painter.save();
    painter.setClipRect(content);
    painter.drawText(content, alignment | Qt::AlignVCenter | Qt::TextSingleLine,
                     metrics.elidedText(text, Qt::ElideRight, content.width()));
    painter.restore();
}
}

// 欠けた値や型が違う値には初期値を使う。組み合わせの異常にも初期値で対応する。
Settings Settings::fromSettings(const QJsonObject &root)
{
    Settings settings;
    for (const auto &field : integerFields)
    {
        int &value = settings.*field.value;
        value = qBound(field.minimum, root.value(field.key).toInt(value), field.maximum);
    }
    const qreal lineWidth = qBound(minimumLineWidthPt, root.value(lineWidthKey).toDouble(settings.lineWidthPt), maximumLineWidthPt);
    settings.lineWidthPt = qRound(lineWidth * 10) / 10.0;
    return settings.validationError().isEmpty() ? settings : Settings{};
}

QJsonObject Settings::toSettings() const
{
    QJsonObject json{{lineWidthKey, lineWidthPt}};
    for (const auto &field : integerFields)
        json[field.key] = this->*field.value;
    return json;
}

QMarginsF Settings::margins() const
{
    return QMarginsF(leftMarginMm, topMarginMm, rightMarginMm, bottomMarginMm);
}

QString Settings::validationError() const
{
    if (blankWidthMm(*this) < minimumBlankColumnMm * blankColumns)
        return "手書き用空欄は1列につき12 mm以上必要です。左右の余白、学年・生徒名・学校名の列幅、または空欄の列数を減らしてください。";

    if (rowHeightMm(*this) < minimumRowHeightMm(*this))
        return "1行に文字が収まりません。1ページあたりの生徒数、文字サイズ、または上下の余白を減らしてください。";

    return {};
}

// プレビューと印刷で同じ用紙と余白を使い、印刷先の制約で表が欠ける場合は中止する。
QString configurePrinter(QPrinter &printer, const Settings &settings)
{
    printer.setFullPage(false);
    const QPageSize paper(QPageSize::A4);
    if (!printer.setPageSize(paper) || !printer.setPageOrientation(QPageLayout::Portrait) ||
        printer.pageLayout().pageSize().id() != QPageSize::A4 || printer.pageLayout().orientation() != QPageLayout::Portrait)
        return "選択したプリンターでA4縦を使用できません。";

    if (!printer.setPageMargins(settings.margins(), QPageLayout::Millimeter) ||
        printer.pageLayout().margins(QPageLayout::Millimeter) != settings.margins())
        return "選択したプリンターで指定の余白を使用できません。「設定」→「出力」→「生徒一覧印刷」で余白を広げてください。";

    return {};
}

QString render(QPrinter &printer, const QList<Row> &rows, const Settings &settings)
{
    if (rows.isEmpty())
        return {};

    QPainter painter;
    if (!painter.begin(&printer))
        return "プリンターへの出力を開始できません。";

    // 用紙上の寸法を基準に描き、プリンターの解像度に合わせて座標を変換する。
    painter.scale(printer.logicalDpiX() / unitsPerInch, printer.logicalDpiY() / unitsPerInch);
    const qreal lineWidth = settings.lineWidthPt * 10;
    painter.translate(lineWidth / 2, lineWidth / 2);
    painter.setPen(QPen(Qt::black, lineWidth));

    const qreal width = tableSizeMm(settings).width() * unitsPerMm;
    const qreal headerHeight = headerHeightMm(settings) * unitsPerMm;
    const qreal rowHeight = rowHeightMm(settings) * unitsPerMm;
    const qreal blankWidth = blankWidthMm(settings) * unitsPerMm / settings.blankColumns;
    const qreal gradeEdge = settings.gradeWidthMm * unitsPerMm;
    const qreal nameEdge = gradeEdge + settings.nameWidthMm * unitsPerMm;
    const qreal schoolEdge = nameEdge + settings.schoolWidthMm * unitsPerMm;
    const QRectF columns[] = {
        QRectF(0, 0, gradeEdge, rowHeight),
        QRectF(gradeEdge, 0, nameEdge - gradeEdge, rowHeight),
        QRectF(nameEdge, 0, schoolEdge - nameEdge, rowHeight),
    };
    const QString headers[] = {"学年", "生徒名", "学校名"};

    QFont bodyFont = painter.font();
    bodyFont.setPixelSize(settings.fontPointSize * 10);
    bodyFont.setHintingPreference(QFont::PreferNoHinting);
    QFont headerFont = bodyFont;
    headerFont.setBold(true);
    const QFontMetricsF bodyMetrics(bodyFont, &printer);
    const QFontMetricsF headerMetrics(headerFont, &printer);

    for (qsizetype first = 0; first < rows.size(); first += settings.rowsPerPage)
    {
        // 次の生徒がいる場合だけ改ページし、最後のページも同じ行高で描く。
        if (first > 0 && !printer.newPage())
            return "生徒一覧を改ページできませんでした。";

        const qsizetype count = qMin<qsizetype>(settings.rowsPerPage, rows.size() - first);
        const qreal bottom = headerHeight + count * rowHeight;
        painter.drawRect(QRectF(0, 0, width, bottom));
        for (const qreal edge : {gradeEdge, nameEdge, schoolEdge})
            painter.drawLine(QLineF(edge, 0, edge, bottom));
        for (int column = 1; column < settings.blankColumns; ++column)
        {
            const qreal edge = schoolEdge + column * blankWidth;
            painter.drawLine(QLineF(edge, 0, edge, bottom));
        }
        for (qsizetype row = 0; row < count; ++row)
        {
            const qreal edge = headerHeight + row * rowHeight;
            painter.drawLine(QLineF(0, edge, width, edge));
        }

        painter.setFont(headerFont);
        for (int column = 0; column < 3; ++column)
        {
            QRectF cell = columns[column];
            cell.setHeight(headerHeight);
            drawCellText(painter, headerMetrics, cell, headers[column], Qt::AlignHCenter);
        }

        painter.setFont(bodyFont);
        for (qsizetype row = 0; row < count; ++row)
        {
            const Row &student = rows.at(first + row);
            const qreal top = headerHeight + row * rowHeight;
            drawCellText(painter, bodyMetrics, columns[0].translated(0, top), student.grade, Qt::AlignHCenter);
            drawCellText(painter, bodyMetrics, columns[1].translated(0, top), student.name, Qt::AlignLeft);
            drawCellText(painter, bodyMetrics, columns[2].translated(0, top), student.school, Qt::AlignLeft);
        }
    }

    if (!painter.end() || printer.printerState() == QPrinter::Error || printer.printerState() == QPrinter::Aborted)
        return "生徒一覧を印刷できませんでした。";

    return {};
}
}
