#ifndef MANUALDOCUMENT_H
#define MANUALDOCUMENT_H

#include <QJsonObject>
#include <QString>
#include <QUrl>
#include <QVector>

class QTextDocument;

struct ManualPage
{
    QString category;
    QString title;
    QString id;
    QUrl resourceUrl;
    QString markdown;
    QString searchText;
};

bool loadManualPages(QVector<ManualPage> *pages, QString *error); // 内蔵の目次と本文を検証し、検索用のテキストを準備する
void renderManualPage(QTextDocument *document, const ManualPage &page, const QJsonObject &settings); // Markdown本文へ設定の文字サイズ・色・行間を適用する

#endif // MANUALDOCUMENT_H
