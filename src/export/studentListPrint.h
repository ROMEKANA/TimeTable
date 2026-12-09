#ifndef STUDENTLISTPRINT_H
#define STUDENTLISTPRINT_H

#include <QJsonObject>
#include <QList>
#include <QMarginsF>
#include <QString>

class QPrinter;

namespace StudentListPrint
{
inline constexpr char lineWidthKey[] = "studentListPrintLineWidthPt";
inline constexpr double minimumLineWidthPt = 0.2;
inline constexpr double maximumLineWidthPt = 2.0;

struct Settings
{
    int rowsPerPage = 20;
    int blankColumns = 1;
    int fontPointSize = 11;
    int gradeWidthMm = 18;
    int nameWidthMm = 36;
    int schoolWidthMm = 45;
    int topMarginMm = 10;
    int bottomMarginMm = 10;
    int leftMarginMm = 10;
    int rightMarginMm = 10;
    double lineWidthPt = 0.5;

    static Settings fromSettings(const QJsonObject &root); // 不足項目を初期値で補い、描画できる組み合わせにする
    QJsonObject toSettings() const; // master.json に追加できる数値項目を返す
    QMarginsF margins() const; // Qtの左・上・右・下の順で返す
    QString validationError() const; // 用紙に収まらない組み合わせを案内する
};

struct IntegerField
{
    const char *key;
    const char *label;
    const char *suffix;
    int Settings::*value;
    int minimum;
    int maximum;
};

// 保存値の補正と入力欄で同じ範囲を使う。
inline constexpr IntegerField integerFields[] = {
    {"studentListPrintRowsPerPage", "1ページあたりの生徒数", " 人", &Settings::rowsPerPage, 1, 40},
    {"studentListPrintBlankColumns", "手書き用空欄の列数", " 列", &Settings::blankColumns, 1, 5},
    {"studentListPrintFontPointSize", "文字サイズ", " pt", &Settings::fontPointSize, 7, 18},
    {"studentListPrintGradeWidthMm", "学年の列幅", " mm", &Settings::gradeWidthMm, 16, 30},
    {"studentListPrintNameWidthMm", "生徒名の列幅", " mm", &Settings::nameWidthMm, 22, 60},
    {"studentListPrintSchoolWidthMm", "学校名の列幅", " mm", &Settings::schoolWidthMm, 22, 70},
    {"studentListPrintTopMarginMm", "上余白", " mm", &Settings::topMarginMm, 5, 40},
    {"studentListPrintBottomMarginMm", "下余白", " mm", &Settings::bottomMarginMm, 5, 40},
    {"studentListPrintLeftMarginMm", "左余白", " mm", &Settings::leftMarginMm, 5, 40},
    {"studentListPrintRightMarginMm", "右余白", " mm", &Settings::rightMarginMm, 5, 40},
};

struct Row
{
    QString grade;
    QString name;
    QString school;
};

QString configurePrinter(QPrinter &printer, const Settings &settings); // A4縦と指定余白を適用し、対応しないプリンターを検出する
QString render(QPrinter &printer, const QList<Row> &rows, const Settings &settings); // 構成済みのプリンターへ生徒一覧を描画する
}

#endif
