#include "mainwindow.h"
#include "pdfoutputsettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPdfDocument>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QPrinter>
#include <QStatusBar>
#include <QTemporaryFile>
#include <QTimer>

// Qtのプレビューから実際のPDFファイルへの保存が選ばれたときだけ、安全な保存処理を通す。
void MainWindow::execPrintPreview(QPrintPreviewDialog &preview, const std::function<void(QPrinter *)> &render)
{
    execCheckedPreview(preview, [render](QPrinter *printer)
    {
        render(printer);
        return true;
    });
}

void MainWindow::execCheckedPreview(QPrintPreviewDialog &preview, const std::function<bool(QPrinter *)> &render)
{
    QString savedPath;
    bool failed = false;
    const auto connection = connect(&preview, &QPrintPreviewDialog::paintRequested, this, [&](QPrinter *printer)
    {
        const QString path = printer->outputFileName();
        if (printer->outputFormat() != QPrinter::PdfFormat || path.isEmpty())
            failed |= !render(printer);
        else if (renderPdfToFile(printer, path, render))
            savedPath = path;
        else failed = true;
    });

    const int result = preview.exec();
    disconnect(connection);
    if (failed)
        QMessageBox::warning(this, "印刷エラー", "描画または出力に失敗しました。再印刷の前に出力済みのページを確認してください。");
    if (result == QDialog::Accepted && !savedPath.isEmpty())
        showPdfOutputLocation({savedPath}, "PDFを保存しました", PdfOutputSettings::OpenAfterExport);
}

// 保存先と同じフォルダーに描画し、完成した一時PDFを検証してから保存する。
bool MainWindow::renderPdfToFile(QPrinter *printer, const QString &filePath, const std::function<bool(QPrinter *)> &render)
{
    QTemporaryFile staged(QFileInfo(filePath).absolutePath() + "/.timetable-pdf-XXXXXX.pdf");
    if (!staged.open())
    {
        QMessageBox::warning(this, "PDF出力エラー", "出力先に一時ファイルを作成できません。元のPDFは変更していません。");
        return false;
    }
    staged.close();
    const QString originalPath = printer->outputFileName();
    printer->setOutputFileName(staged.fileName());
    const bool saved = render(printer) && finishPdfExport(staged.fileName(), filePath, printer);
    printer->setOutputFileName(originalPath);
    return saved;
}

// 正常に保存したパスから表示先を求める。表示の結果はPDFの保存結果に影響しない。
bool MainWindow::showPdfOutputLocation(const QStringList &savedPaths, const QString &message, const char *settingKey)
{
    if (savedPaths.isEmpty() || !PdfOutputSettings::openAfterSave(localSettings, settingKey))
        return false;

    const QFileInfo first(savedPaths.constFirst());
    const bool selectFile = savedPaths.size() == 1;
    const QString location = selectFile ? first.absoluteFilePath() : first.absolutePath();
    statusBar()->showMessage(message, 5000);
    openInFileExplorer(location, selectFile,
        message + "が、保存先を開けませんでした。\n" + QDir::toNativeSeparators(location));
    return true;
}

// 出力したPDFを検証し、既存PDFの退避後に置き換える。
bool MainWindow::finishPdfExport(const QString &temporaryPath, const QString &filePath, QPrinter *printer)
{
    QPdfDocument document;
    if (printer->printerState() == QPrinter::Error || printer->printerState() == QPrinter::Aborted ||
        document.load(temporaryPath) != QPdfDocument::Error::None || document.pageCount() <= 0)
    {
        QMessageBox::warning(this, "PDF出力エラー", "有効なPDFを生成できませんでした。元のファイルは変更していません。");
        return false;
    }
    document.close();
    QFile output(temporaryPath);
    if (!output.open(QIODevice::ReadOnly))
    {
        QMessageBox::warning(this, "PDF出力エラー", "生成したPDFを読み込めませんでした。元ファイルは変更していません。");
        return false;
    }
    const QByteArray bytes = output.readAll();
    if (output.error() != QFileDevice::NoError || bytes.isEmpty())
    {
        QMessageBox::warning(this, "PDF出力エラー", "生成したPDFを最後まで読み込めませんでした。元ファイルは変更していません。");
        return false;
    }
    QString error;
    QFile original(filePath);
    if (original.exists())
    {
        if (!original.open(QIODevice::ReadOnly))
        {
            QMessageBox::warning(this, "PDF出力エラー", "既存PDFを退避できません: " + filePath);
            return false;
        }
        const QByteArray previous = original.readAll();
        if (original.error() != QFileDevice::NoError || !safeStorage.snapshot(filePath, previous, &error))
        {
            QMessageBox::warning(this, "PDF出力エラー", "既存PDFの退避に失敗しました。\n" + error);
            return false;
        }
        original.close();
    }
    if (!DataIntegrity::atomicWrite(filePath, bytes, &error))
    {
        QMessageBox::warning(this, "PDF出力エラー", error);
        return false;
    }
    return true;
}
