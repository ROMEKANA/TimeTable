#include "manualdocument.h"

#include <QColor>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>

namespace
{
constexpr auto resourceRoot = ":/manual/";
constexpr auto markdownFeatures = QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) |
                                  QTextDocument::MarkdownNoHTML;

// 内蔵ファイルだけを読み込み、不正なUTF-8や過大なファイルを検出する。
bool readManualResource(const QString &path, QString *text, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        *error = "内蔵マニュアルを開けません：" + path;
        return false;
    }

    constexpr qint64 maxBytes = 2 * 1024 * 1024;
    const QByteArray bytes = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > maxBytes)
    {
        *error = "内蔵マニュアルを読み込めないか、2 MiBを超えています：" + path;
        return false;
    }

    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    *text = decoder(bytes);
    if (decoder.hasError())
    {
        *error = "内蔵マニュアルの文字コードがUTF-8ではありません：" + path;
        return false;
    }
    return true;
}
}

// 目次の順でページを読み、検索結果に使うプレーンテキストを準備する。
bool loadManualPages(QVector<ManualPage> *pages, QString *error)
{
    *error = "内蔵マニュアルの目次が不正です（index.json）。";
    QString index;
    if (!readManualResource(QString(resourceRoot) + "index.json", &index, error)) return false;
    const QJsonArray categories = QJsonDocument::fromJson(index.toUtf8()).object().value("categories").toArray();
    if (categories.isEmpty()) return false;

    const QRegularExpression idPattern(R"(\A[A-Za-z0-9_-]+\z)");
    const QRegularExpression filePattern(R"(\A(?:[A-Za-z0-9_-]+/)*[A-Za-z0-9_-]+\.md\z)");
    const QRegularExpression titleFormatting(R"(([\\*_\[\]<>]))");
    QSet<QString> categoryTitles;
    QSet<QString> ids;
    QSet<QString> files;
    QVector<ManualPage> loaded;
    QTextDocument searchDocument;
    for (const QJsonValue &categoryValue : categories)
    {
        const QJsonObject category = categoryValue.toObject();
        const QString categoryTitle = category.value("title").toString().trimmed();
        const QJsonArray entries = category.value("pages").toArray();
        if (categoryTitle.isEmpty() || categoryTitles.contains(categoryTitle) || entries.isEmpty()) return false;
        categoryTitles.insert(categoryTitle);

        for (const QJsonValue &entry : entries)
        {
            const QJsonObject page = entry.toObject();
            const QString title = page.value("title").toString().trimmed();
            const QString id = page.value("id").toString();
            const QString file = page.value("file").toString();
            if (title.isEmpty() || title.contains('\n') || title.contains('\r') ||
                !idPattern.match(id).hasMatch() || ids.contains(id) ||
                !filePattern.match(file).hasMatch() || files.contains(file))
            {
                return false;
            }
            ids.insert(id);
            files.insert(file);

            const QString path = resourceRoot + file;
            QString body;
            if (!readManualResource(path, &body, error)) return false;
            if (body.trimmed().isEmpty())
            {
                *error = "内蔵マニュアルの本文が空です：" + path;
                return false;
            }

            // 目次のタイトルを先頭の見出しに使い、本文は通常のMarkdownとして読む。
            QString heading = title;
            heading.replace(titleFormatting, QStringLiteral(R"(\\1)"));
            const QString markdown = "# " + heading + "\n\n" + body;
            searchDocument.setMarkdown(markdown, markdownFeatures);
            const QString searchText = (categoryTitle + ' ' + searchDocument.toPlainText()).toCaseFolded();
            loaded.append({categoryTitle, title, id, QUrl("qrc" + path), markdown, searchText});
        }
    }

    *pages = std::move(loaded);
    error->clear();
    return true;
}

// Markdown本文へ設定の文字サイズ・色・行間を適用する
void renderManualPage(QTextDocument *document, const ManualPage &page, const QJsonObject &settings)
{
    const auto number = [&settings](const char *key, int fallback, int min, int max)
    {
        return qBound(min, settings.value(key).toInt(fallback), max);
    };
    const auto color = [&settings](const char *key, const char *fallback)
    {
        const QColor value(settings.value(key).toString(fallback));
        return value.isValid() ? value : QColor(fallback);
    };
    QFont font(settings.value("manualFontFamily").toString("Yu Gothic UI"));
    font.setPointSize(number("manualBodyFontSize", 11, 6, 48));
    document->setDefaultFont(font);
    document->setDocumentMargin(number("manualMargin", 16, 0, 80));
    document->setBaseUrl(page.resourceUrl);
    // 本文内の相対画像パスは、このページと同じリソースフォルダーを基準に解決する。
    document->setMarkdown(page.markdown, markdownFeatures);

    const int sizes[] = {font.pointSize(), number("manualTitleFontSize", 22, 6, 72),
                         number("manualHeadingFontSize", 16, 6, 72), number("manualSubheadingFontSize", 13, 6, 72)};
    // 変更中にfragment iteratorを無効化しないよう書式を先に収集する。
    struct Span { int position; int length; QTextCharFormat format; };
    QVector<Span> spans;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next())
    {
        const int headingLevel = block.blockFormat().headingLevel();
        const bool codeBlock = block.blockFormat().hasProperty(QTextFormat::BlockCodeFence);
        QTextCursor cursor(block);
        QTextBlockFormat format = block.blockFormat();
        format.setLineHeight(number("manualLineHeight", 140, 100, 240), QTextBlockFormat::ProportionalHeight);
        format.setBottomMargin(number("manualParagraphSpacing", 8, 0, 48));
        if (headingLevel > 0) format.setTopMargin(12);
        cursor.setBlockFormat(format);
        for (auto it = block.begin(); !it.atEnd(); ++it)
        {
            const QTextFragment fragment = it.fragment();
            if (!fragment.isValid()) continue;
            QTextCharFormat style = fragment.charFormat();
            const bool important = style.fontItalic() && !codeBlock;
            style.setFontPointSize(sizes[qBound(0, headingLevel, 3)]);
            style.setForeground(color(headingLevel > 0 ? "manualHeadingColor" : "manualTextColor",
                                      headingLevel > 0 ? "#244765" : "#202020"));
            if (style.isAnchor()) style.setForeground(color("manualLinkColor", "#1565c0"));
            if (important)
            {
                style.setFontItalic(false);
                style.setForeground(color("manualImportantColor", "#c62828"));
            }
            spans.append({fragment.position(), fragment.length(), style});
        }
    }
    for (const Span &span : spans)
    {
        QTextCursor cursor(document);
        cursor.setPosition(span.position);
        cursor.setPosition(span.position + span.length, QTextCursor::KeepAnchor);
        cursor.setCharFormat(span.format);
    }
}
