#include "mainwindow.h"
#include "pdfoutputsettings.h"
#include "guidanceReportPrint.h"
#include "printText.h"
#include "teacherDailyReportPrint.h"
#include "ui_mainwindow.h"
#include <QTimer>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QTemporaryFile>
#include <QPdfDocument>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QLocale>
#include <QMap>
#include <QMessageBox>
#include <QModelIndex>
#include <QPaintDevice>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPen>
#include <QPrintDialog>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QPrinter>
#include <QPointF>
#include <QPushButton>
#include <QRect>
#include <QRectF>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStatusBar>
#include <QStringList>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
    // 授業記録を日付・時限・講師・生徒の順で比較する
    bool lessonRecordLess(const LessonRecord &a, const LessonRecord &b)
    {
        if (a.date != b.date)
        {
            return a.date < b.date;
        }

        if (a.periodIndex != b.periodIndex)
        {
            return a.periodIndex < b.periodIndex;
        }

        if (a.teacherName != b.teacherName)
        {
            return a.teacherName < b.teacherName;
        }

        if (a.teacherIndex != b.teacherIndex)
        {
            return a.teacherIndex < b.teacherIndex;
        }

        if (a.studentIndex != b.studentIndex)
        {
            return a.studentIndex < b.studentIndex;
        }

        return a.studentName < b.studentName;
    }
}

// 出力タブの各ボタンを印刷・コピー処理へ接続する
void MainWindow::setupExportTab()
{
    connect(ui->printButton, &QPushButton::clicked, this, &MainWindow::showSchedulePrintPreview);
    connect(ui->schedulePdfOutputButton, &QPushButton::clicked, this, &MainWindow::exportSchedulePdf);
    connect(ui->printButton_2, &QPushButton::clicked, this, &MainWindow::showTeacherDailyPrintPreview);
    connect(ui->studentListPrintButton, &QPushButton::clicked, this, &MainWindow::showStudentListPrintPreview);
    connect(ui->outputStudentSchedule, &QPushButton::clicked, this, &MainWindow::copyStudentScheduleToClipboard);
    connect(ui->outputStudentScheduleForDateRange, &QPushButton::clicked, this, &MainWindow::copyStudentScheduleForDateRangeToClipboard);
    connect(ui->salaryStatementButton, &QPushButton::clicked, this, &MainWindow::showSalaryStatementPrintPreview);
    connect(ui->salaryStatementPdfButton, &QPushButton::clicked, this, &MainWindow::exportSalaryStatementPdf);
    connect(ui->guidanceReportButton, &QPushButton::clicked, this, &MainWindow::showGuidanceReportPrintPreview);
}

// 現在の時間割の印刷プレビューを表示する
void MainWindow::showSchedulePrintPreview()
{
    if (!confirmSaveScheduleChanges("印刷前の保存"))
    {
        return;
    }

    if (schedule.isEmpty() || periods.isEmpty())
    {
        QMessageBox::warning(
            this,
            "印刷できません",
            "時間割データがありません。");
        return;
    }

    QPrinter printer(QPrinter::HighResolution);

    QPageLayout layout(
        QPageSize(QPageSize::A4),
        QPageLayout::Landscape,
        QMarginsF(8, 8, 8, 8));

    printer.setPageLayout(layout);
    printer.setDocName("時間割表");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("時間割表 - 印刷プレビュー");

    execPrintPreview(preview, [this](QPrinter *target) { renderScheduleForPrint(target); });
}

// 読み込み済みの生徒を画面と同じ順で印刷し、時間割や生徒の保存処理を通さない。
void MainWindow::showStudentListPrintPreview()
{
    QList<StudentListPrint::Row> rows;
    for (const GradeStudents &group : allStudents)
        for (const StudentData &student : group.students)
            rows.append({group.Grade, student.Name, student.school});

    if (rows.isEmpty())
    {
        QMessageBox::information(this, "生徒一覧印刷", "登録されている生徒がいません。");
        return;
    }

    const auto settings = studentListPrintSettings;
    QPrinter previewPrinter(QPrinter::HighResolution);
    previewPrinter.setOutputFormat(QPrinter::PdfFormat);
    const QString layoutError = StudentListPrint::configurePrinter(previewPrinter, settings);
    if (!layoutError.isEmpty())
    {
        QMessageBox::warning(this, "生徒一覧印刷", layoutError);
        return;
    }

    // 用紙と余白は設定画面で管理し、プレビュー内ではページ移動・拡大縮小と印刷を行う。
    QDialog dialog(this);
    dialog.setObjectName("studentListPrintPreviewDialog");
    dialog.setWindowTitle("生徒一覧 - 印刷プレビュー");
    dialog.resize(800, 720);
    auto *layout = new QVBoxLayout(&dialog);
    auto *toolbar = new QHBoxLayout;
    auto *preview = new QPrintPreviewWidget(&previewPrinter, &dialog);
    auto *previous = new QPushButton("前のページ", &dialog);
    auto *next = new QPushButton("次のページ", &dialog);
    auto *pages = new QLabel(&dialog);
    auto *zoomOut = new QPushButton("縮小", &dialog);
    auto *zoomIn = new QPushButton("拡大", &dialog);
    auto *fit = new QPushButton("全体表示", &dialog);
    for (auto *button : {previous, next, zoomOut, zoomIn, fit})
        button->setAutoDefault(false);
    toolbar->addWidget(previous);
    toolbar->addWidget(pages);
    toolbar->addWidget(next);
    toolbar->addStretch();
    toolbar->addWidget(zoomOut);
    toolbar->addWidget(zoomIn);
    toolbar->addWidget(fit);
    layout->addLayout(toolbar);
    layout->addWidget(preview);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *print = buttons->addButton("印刷…", QDialogButtonBox::ActionRole);
    print->setAutoDefault(false);
    layout->addWidget(buttons);

    connect(previous, &QPushButton::clicked, preview, [preview]() { preview->setCurrentPage(preview->currentPage() - 1); });
    connect(next, &QPushButton::clicked, preview, [preview]() { preview->setCurrentPage(preview->currentPage() + 1); });
    connect(zoomOut, &QPushButton::clicked, preview, [preview]() { preview->zoomOut(); });
    connect(zoomIn, &QPushButton::clicked, preview, [preview]() { preview->zoomIn(); });
    connect(fit, &QPushButton::clicked, preview, &QPrintPreviewWidget::fitInView);
    connect(preview, &QPrintPreviewWidget::previewChanged, &dialog, [=]()
    {
        pages->setText(QString("%1 / %2").arg(preview->currentPage()).arg(preview->pageCount()));
        previous->setEnabled(preview->currentPage() > 1);
        next->setEnabled(preview->currentPage() < preview->pageCount());
    });

    QString previewError;
    connect(preview, &QPrintPreviewWidget::paintRequested, &dialog, [&](QPrinter *printer)
    {
        previewError = StudentListPrint::render(*printer, rows, settings);
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(print, &QPushButton::clicked, &dialog, [&]()
    {
        QPrinter printer(QPrinter::HighResolution);
        printer.setDocName("生徒一覧");
        QString pdfPath;
        if (printer.outputFormat() == QPrinter::NativeFormat)
        {
            // 初期表示をA4縦にし、プリンター選択後に実際の用紙と余白を再確認する。
            StudentListPrint::configurePrinter(printer, settings);
            QPrintDialog printDialog(&printer, &dialog);
            printDialog.setOptions(QAbstractPrintDialog::PrintToFile | QAbstractPrintDialog::PrintCollateCopies);
            if (printDialog.exec() != QDialog::Accepted)
                return;
        }
        else
        {
            // プリンターがない端末では、既存のQtプレビューと同様にPDFへ保存できる。
            QFileDialog fileDialog(&dialog, "生徒一覧をPDFに保存", "生徒一覧.pdf", "PDF (*.pdf)");
            fileDialog.setAcceptMode(QFileDialog::AcceptSave);
            fileDialog.setDefaultSuffix("pdf");
            if (fileDialog.exec() != QDialog::Accepted)
                return;
            pdfPath = fileDialog.selectedFiles().constFirst();
        }

        QString error = StudentListPrint::configurePrinter(printer, settings);
        const auto render = [&](QPrinter *target)
        {
            error = StudentListPrint::render(*target, rows, settings);
            return error.isEmpty();
        };
        const bool saved = error.isEmpty() && (pdfPath.isEmpty()
            ? render(&printer)
            : renderPdfToFile(&printer, pdfPath, render));
        if (saved)
        {
            dialog.accept();
            if (!pdfPath.isEmpty())
                showPdfOutputLocation({pdfPath}, "生徒一覧PDFを保存しました", PdfOutputSettings::OpenAfterExport);
        }
        else if (!error.isEmpty())
            QMessageBox::warning(&dialog, "生徒一覧印刷", error);
    });

    preview->updatePreview();
    if (!previewError.isEmpty())
    {
        QMessageBox::warning(this, "生徒一覧印刷", previewError);
        return;
    }
    dialog.exec();
}

// 現在の時間割を指定先のPDFへ出力する
void MainWindow::exportSchedulePdf()
{
    if (!confirmSaveScheduleChanges("PDF出力前の保存"))
    {
        return;
    }

    if (schedule.isEmpty() || periods.isEmpty())
    {
        QMessageBox::warning(
            this,
            "PDF出力できません",
            "時間割データがありません。");
        return;
    }

    QDir outputDir(lastDialogDirectory("lastSchedulePdfDirectory", resolvedPdfDirectory(schedulePdfOutputDir)));

    if (!outputDir.exists())
    {
        outputDir.mkpath(".");
    }

    QString filePath = QFileDialog::getSaveFileName(
        this,
        "時間割表PDFを保存",
        outputDir.filePath(scheduleMonday.toString("yyyy-MM-dd") + "の時間割.pdf"),
        "PDF files (*.pdf)");

    if (filePath.trimmed().isEmpty())
    {
        return;
    }

    rememberDialogDirectory("lastSchedulePdfDirectory", filePath);
    if (!filePath.endsWith(".pdf", Qt::CaseInsensitive))
    {
        filePath += ".pdf";
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setOutputFormat(QPrinter::PdfFormat);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Landscape,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("時間割表");

    if (!renderPdfToFile(&printer, filePath, [this](QPrinter *target)
    {
        renderScheduleForPrint(target);
        return true;
    }))
        return;
    const QString message = "時間割表PDFを保存しました";
    if (!showPdfOutputLocation({filePath}, message, PdfOutputSettings::OpenAfterExport))
        statusBar()->showMessage(message, 2000);
}

// 講師と日付を選び、日別授業一覧の印刷プレビューを表示する
void MainWindow::showTeacherDailyPrintPreview()
{
    if (!updateCell()) return;

    QString teacherName;
    QDate date;

    if (!selectTeacherScheduleOptions(
            &teacherName,
            &date,
            "講師向け印刷",
            ui->teacherComboBox->currentText().trimmed()))
    {
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("講師向け授業一覧");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("講師向け授業一覧 - 印刷プレビュー");

    execPrintPreview(preview,
        [this, teacherName, date](QPrinter *previewPrinter)
        {
            renderTeacherDailyReportForPrint(previewPrinter, teacherName, date);
        });

}

// 生徒と授業を選び、指導報告書の印刷プレビューを表示する
void MainWindow::showGuidanceReportPrintPreview()
{
    const auto selection = selectStudentSubject(StudentSelectionPurpose::GuidanceReport);
    if (!selection) return;

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("指導報告書");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("指導報告書 - 印刷プレビュー");

    execPrintPreview(preview,
        [this, selection = *selection](QPrinter *previewPrinter)
        {
            renderGuidanceReportFormatForPrint(
                previewPrinter,
                selection.grade,
                selection.studentName,
                selection.subjectName,
                selection.materialNames);
        });

}

// 選択中セルの授業で指導報告書の印刷プレビューを表示する
void MainWindow::showSelectedCellGuidanceReportPrintPreview()
{
    if (!updateCell()) return;

    const int row = ui->scheduleTable->currentRow();
    const int column = ui->scheduleTable->currentColumn();

    if (!isValidCellIndex(row, column))
    {
        statusBar()->showMessage("指導報告書を作成するセルを選択してください", 2000);
        return;
    }

    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const int periodIndex = periodIndexFromTableRow(row);
    const int studentIndex = studentIndexFromTableRow(row);
    const LessonData lesson =
        schedule[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];

    QStringList materialNames;

    if (!lessonDataIsEmpty(lesson) && !lesson.studentName.trimmed().isEmpty())
    {
        materialNames =
            materialNamesForStudentSubject(
                lesson.studentGrade,
                lesson.studentName,
                lesson.subject);
    }

    while (materialNames.size() > 3)
    {
        materialNames.removeLast();
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("指導報告書");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("指導報告書 - 印刷プレビュー");

    execPrintPreview(preview,
        [this, lesson, materialNames](QPrinter *previewPrinter)
        {
            renderGuidanceReportFormatForPrint(
                previewPrinter,
                lesson.studentGrade,
                lesson.studentName,
                lesson.subject,
                materialNames);
        });

}

// 選択中セルの授業で指導報告書の印刷画面を開く
void MainWindow::printSelectedCellGuidanceReport()
{
    if (!updateCell()) return;

    const int row = ui->scheduleTable->currentRow();
    const int column = ui->scheduleTable->currentColumn();

    if (!isValidCellIndex(row, column))
    {
        statusBar()->showMessage("指導報告書を印刷するセルを選択してください", 2000);
        return;
    }

    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const int periodIndex = periodIndexFromTableRow(row);
    const int studentIndex = studentIndexFromTableRow(row);
    const LessonData lesson =
        schedule[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];

    QStringList materialNames;

    if (!lessonDataIsEmpty(lesson) && !lesson.studentName.trimmed().isEmpty())
    {
        materialNames =
            materialNamesForStudentSubject(
                lesson.studentGrade,
                lesson.studentName,
                lesson.subject);
    }

    while (materialNames.size() > 3)
    {
        materialNames.removeLast();
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("指導報告書");

    QPrintDialog printDialog(&printer, this);
    printDialog.setWindowTitle("指導報告書 - 印刷");

    if (printDialog.exec() != QDialog::Accepted)
    {
        return;
    }

    renderGuidanceReportFormatForPrint(
        &printer,
        lesson.studentGrade,
        lesson.studentName,
        lesson.subject,
        materialNames);
}

// 作成した予定表を指定の出力欄へ表示し、同じ文面をクリップボードへコピーする。
void MainWindow::showStudentScheduleOutput(const QString &text, QTextEdit *output)
{
    QApplication::clipboard()->setText(text);
    (output == nullptr ? ui->studentScheduleOutputTextEdit : output)->setPlainText(text);
}

// 選択した生徒の予定表をクリップボードへコピーする
void MainWindow::copyStudentScheduleToClipboard()
{
    if (!updateCell()) return;

    const auto selection = selectStudentSubject(StudentSelectionPurpose::Schedule);
    if (!selection) return;

    const QString text = studentScheduleText(selection->grade, selection->studentName, selection->subjectName);

    if (text.isEmpty())
    {
        QMessageBox::information(this, "生徒予定表", "予定が見つかりませんでした。");
        return;
    }

    showStudentScheduleOutput(text);
    statusBar()->showMessage("生徒予定表をクリップボードにコピーしました", 2000);
}

// 選択した生徒と期間の予定表をクリップボードへコピーする
void MainWindow::copyStudentScheduleForDateRangeToClipboard()
{
    if (!updateCell()) return;

    const auto selection = selectStudentSubject(StudentSelectionPurpose::DateRange);
    if (!selection) return;

    studentScheduleRangeStartDate = selection->startDate;
    studentScheduleRangeEndDate = selection->endDate;

    const QString text = studentScheduleText(selection->grade, selection->studentName, selection->subjectName,
                                             selection->startDate, selection->endDate);

    if (text.isEmpty())
    {
        QMessageBox::information(
            this,
            "期間指定の生徒予定表",
            "指定期間に予定が見つかりませんでした。");
        return;
    }

    showStudentScheduleOutput(text);
    statusBar()->showMessage(
        "指定期間の生徒予定表をクリップボードにコピーしました",
        2000);
}

// 生徒一覧で選択中の生徒予定表をクリップボードへコピーする
void MainWindow::copySelectedStudentScheduleToClipboard()
{
    studentDeselectTimer->stop();
    // 出力後に、直前の再クリックによる選択解除が遅れて実行されるのを防ぐ。
    if (!updateCell()) return;

    const QModelIndex modelIndex = ui->studentListView->currentIndex();

    if (!modelIndex.isValid())
    {
        QMessageBox::information(this, "生徒予定表", "生徒一覧から生徒を選択してください。");
        return;
    }

    const int gradeIndex = modelIndex.data(Qt::UserRole).toInt();
    const int studentIndex = modelIndex.data(Qt::UserRole + 1).toInt();

    if (gradeIndex < 0 || gradeIndex >= allStudents.size() ||
        studentIndex < 0 ||
        studentIndex >= allStudents[gradeIndex].students.size())
    {
        QMessageBox::information(this, "生徒予定表", "生徒一覧から生徒を選択してください。");
        return;
    }

    const QString grade = allStudents[gradeIndex].Grade;
    const QString studentName = allStudents[gradeIndex].students[studentIndex].Name;
    const QString text = studentScheduleText(grade, studentName, QString());

    if (text.isEmpty())
    {
        QMessageBox::information(this, "生徒予定表", "予定が見つかりませんでした。");
        return;
    }

    showStudentScheduleOutput(text);
    statusBar()->showMessage("生徒予定表をクリップボードにコピーしました", 2000);
}

// 講師一覧で選択中の講師予定表をクリップボードへコピーする
void MainWindow::copySelectedTeacherScheduleToClipboard()
{
    if (!updateCell()) return;

    const QModelIndex modelIndex = ui->teacherListView->currentIndex();

    if (!modelIndex.isValid())
    {
        QMessageBox::information(this, "講師予定表", "講師一覧から講師を選択してください。");
        return;
    }

    const int teacherIndex = modelIndex.data(Qt::UserRole).toInt();

    if (teacherIndex < 0 || teacherIndex >= teachers.size())
    {
        QMessageBox::information(this, "講師予定表", "講師一覧から講師を選択してください。");
        return;
    }

    if (!scheduleMonday.isValid())
    {
        QMessageBox::information(this, "講師予定表", "現在の週が設定されていません。");
        return;
    }

    const QString teacherName = teachers[teacherIndex].name.trimmed();
    const QString text = teacherScheduleText(teacherName, scheduleMonday);

    if (text.isEmpty())
    {
        QMessageBox::information(this, "講師予定表", "予定が見つかりませんでした。");
        return;
    }

    QApplication::clipboard()->setText(text);
    statusBar()->showMessage("講師予定表をクリップボードにコピーしました", 2000);
}

// 現在の時間割を印刷デバイスへ描画する
void MainWindow::renderScheduleForPrint(QPrinter *printer)
{
    QPainter painter(printer);

    if (!painter.isActive())
    {
        return;
    }

    painter.setRenderHint(QPainter::Antialiasing, false);

    const int totalTeacherColumns = totalScheduleTeacherColumns();
    if (totalTeacherColumns == 0 || tableRowCount() == 0)
    {
        return;
    }

    const QRectF area = schedulePrintContentRect(printer);

    QFont timeFont = painter.font();
    timeFont.setPointSize(schedulePrintFontPointSize);
    QFontMetrics timeMetrics(timeFont);

    int longestTimeWidth = 0;

    for (const QString &period : periods)
    {
        longestTimeWidth = qMax(
            longestTimeWidth,
            timeMetrics.horizontalAdvance(period));
    }

    const qreal timeColumnWidth = longestTimeWidth + schedulePrintTimeColumnPadding;
    const qreal dayHeaderHeight = schedulePrintDayHeaderHeight;
    const qreal teacherHeaderHeight = schedulePrintTeacherHeaderHeight;
    const qreal headerHeight = dayHeaderHeight + teacherHeaderHeight;
    const qreal teacherColumnWidth =
        (area.width() - timeColumnWidth) / totalTeacherColumns;
    const qreal studentRowHeight =
        (area.height() - headerHeight) / tableRowCount();

    if (teacherColumnWidth <= 0 || studentRowHeight <= 0)
    {
        return;
    }

    drawSchedulePrintHeader(
        &painter,
        area,
        timeColumnWidth,
        teacherColumnWidth,
        dayHeaderHeight,
        teacherHeaderHeight);

    drawSchedulePrintBody(
        &painter,
        area,
        timeColumnWidth,
        teacherColumnWidth,
        headerHeight,
        studentRowHeight);
}

// 学年と名前が一致する生徒データを検索する
bool MainWindow::findStudentData(
    const QString &grade,
    const QString &studentName,
    StudentData *student) const
{
    for (const GradeStudents &gradeStudents : allStudents)
    {
        if (gradeStudents.Grade != grade)
        {
            continue;
        }

        const QString requestedName = studentName.trimmed();

        for (const StudentData &candidate : gradeStudents.students)
        {
            if (candidate.Name.trimmed() == requestedName)
            {
                if (student != nullptr)
                {
                    *student = candidate;
                }

                return true;
            }
        }
    }

    return false;
}

// 名前が一致する講師データを検索する
bool MainWindow::findTeacherData(
    const QString &teacherName,
    TeacherData *teacher) const
{
    for (const TeacherData &candidate : teachers)
    {
        if (candidate.name.trimmed() == teacherName.trimmed())
        {
            if (teacher != nullptr)
            {
                *teacher = candidate;
            }

            return true;
        }
    }

    return false;
}

// 設定と生徒の性別に応じた敬称付き氏名を返す
QString MainWindow::studentNameWithHonorific(
    const QString &grade,
    const QString &studentName,
    bool insertSpace) const
{
    const QString name = studentName.trimmed();

    if (name.isEmpty() || studentHonorificEnabled == 0)
    {
        return name;
    }

    QString suffix = studentHonorificDefaultSuffix.trimmed();
    StudentData student;

    if (findStudentData(grade, name, &student))
    {
        QString genderName;

        if (student.gender > 0 && student.gender <= genders.size())
        {
            genderName = genders.value(student.gender - 1).trimmed();
        }

        if (!studentHonorificSpecialGender.trimmed().isEmpty() &&
            genderName == studentHonorificSpecialGender.trimmed())
        {
            suffix = studentHonorificSpecialSuffix.trimmed();
        }
    }

    if (suffix.isEmpty())
    {
        return name;
    }

    return name + (insertSpace ? " " : "") + suffix;
}

// 講師予定表に使用する講師と日付を選択する
bool MainWindow::selectTeacherScheduleOptions(
    QString *teacherName,
    QDate *date,
    const QString &title,
    const QString &defaultTeacherName)
{
    QStringList teacherNames;

    for (const TeacherData &teacher : teachers)
    {
        const QString name = teacher.name.trimmed();

        if (!name.isEmpty() && !teacherNames.contains(name))
        {
            teacherNames.append(name);
        }
    }

    if (teacherNames.isEmpty())
    {
        QMessageBox::information(this, title, "講師が登録されていません。");
        return false;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(title);

    QFormLayout formLayout(&dialog);
    QListWidget teacherListWidget(&dialog);
    teacherListWidget.addItems(teacherNames);
    teacherListWidget.setMinimumHeight(180);

    const QList<QListWidgetItem *> matches =
        teacherListWidget.findItems(defaultTeacherName.trimmed(), Qt::MatchExactly);

    if (!matches.isEmpty())
    {
        teacherListWidget.setCurrentItem(matches.first());
    }
    else if (teacherListWidget.count() > 0)
    {
        teacherListWidget.setCurrentRow(0);
    }

    const QDate today = QDate::currentDate();
    const QDate salaryDefaultMonth = today.addMonths(-1);
    QDateEdit dateEdit(today, &dialog);
    dateEdit.setCalendarPopup(true);
    dateEdit.setDisplayFormat("yyyy/MM/dd");
    dateEdit.setMinimumDate(QDate(salaryDefaultMonth.year() - 1, 1, 1));
    dateEdit.setMaximumDate(QDate(salaryDefaultMonth.year() + 1, 12, 31));

    formLayout.addRow("講師", &teacherListWidget);
    formLayout.addRow("日付", &dateEdit);

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        &dialog);
    formLayout.addRow(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &dialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &dialog,
        &QDialog::reject);
    connect(
        &teacherListWidget,
        &QListWidget::itemDoubleClicked,
        &dialog,
        &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted)
    {
        return false;
    }

    const QListWidgetItem *selectedTeacher = teacherListWidget.currentItem();

    if (selectedTeacher == nullptr)
    {
        QMessageBox::information(this, title, "講師を選択してください。");
        return false;
    }

    if (teacherName != nullptr)
    {
        *teacherName = selectedTeacher->text().trimmed();
    }

    if (date != nullptr)
    {
        *date = dateEdit.date();
    }

    return true;
}

// 生徒に登録された教科と教材を選択する
std::optional<MainWindow::StudentSubjectSelection> MainWindow::selectStudentSubject(StudentSelectionPurpose purpose)
{
    const bool guidanceReport = purpose == StudentSelectionPurpose::GuidanceReport;
    const bool showDateRange = purpose == StudentSelectionPurpose::DateRange;
    QString title = "生徒予定表";
    if (guidanceReport) title = "指導報告書";
    else if (showDateRange) title = "期間指定の生徒予定表";

    bool hasStudents = false;

    for (const GradeStudents &gradeStudents : allStudents)
    {
        if (!gradeStudents.students.isEmpty())
        {
            hasStudents = true;
            break;
        }
    }

    if (!hasStudents && !guidanceReport)
    {
        QMessageBox::information(this, title, "生徒が登録されていません。");
        return std::nullopt;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.resize(520, 420);

    QFormLayout formLayout(&dialog);
    QListWidget gradeListWidget(&dialog);
    QListWidget studentListWidget(&dialog);
    auto *subjectListWidget = new QListWidget(&dialog);
    auto *materialListWidget = guidanceReport ? new QListWidget(&dialog) : nullptr;
    const QDate defaultStartDate = showDateRange && studentScheduleRangeStartDate.isValid()
        ? studentScheduleRangeStartDate
        : (scheduleMonday.isValid() ? scheduleMonday : mondayOf(QDate::currentDate()));
    const QDate defaultEndDate = showDateRange && studentScheduleRangeEndDate >= defaultStartDate
        ? studentScheduleRangeEndDate : defaultStartDate.addDays(6);
    QDateEdit startDateEdit(defaultStartDate, &dialog);
    QDateEdit endDateEdit(defaultEndDate, &dialog);

    if (showDateRange)
    {
        startDateEdit.setCalendarPopup(true);
        startDateEdit.setDisplayFormat("yyyy/MM/dd");
        endDateEdit.setCalendarPopup(true);
        endDateEdit.setDisplayFormat("yyyy/MM/dd");
        endDateEdit.setMinimumDate(defaultStartDate);

        connect(
            &startDateEdit,
            &QDateEdit::dateChanged,
            &dialog,
            [&endDateEdit](const QDate &date)
            {
                endDateEdit.setMinimumDate(date);

                if (endDateEdit.date() < date)
                {
                    endDateEdit.setDate(date);
                }
            });
    }

    auto currentListText = [](const QListWidget &listWidget) -> QString
    {
        const QListWidgetItem *item = listWidget.currentItem();
        return item == nullptr ? QString() : item->text().trimmed();
    };

    auto setVisibleRows = [](QListWidget *listWidget, int rows)
    {
        if (listWidget == nullptr)
        {
            return;
        }

        const int rowHeight =
            listWidget->sizeHintForRow(0) > 0
                ? listWidget->sizeHintForRow(0)
                : listWidget->fontMetrics().height() + 6;
        listWidget->setMinimumHeight(rowHeight * qMax(1, rows) + 8);
    };

    QStringList gradeItems;

    for (const GradeStudents &gradeStudents : allStudents)
    {
        if (!gradeStudents.students.isEmpty() &&
            !gradeStudents.Grade.trimmed().isEmpty())
        {
            gradeItems.append(gradeStudents.Grade.trimmed());
        }
    }

    gradeListWidget.addItems(gradeItems);
    setVisibleRows(&gradeListWidget, qMax(1, gradeListWidget.count()));
    setVisibleRows(&studentListWidget, studentSelectionVisibleRowCount);
    setVisibleRows(subjectListWidget, studentSelectionVisibleRowCount);

    gradeListWidget.setMinimumWidth(120);
    studentListWidget.setMinimumWidth(180);

    subjectListWidget->setMinimumWidth(160);

    auto updateSubjectNames = [&]()
    {
        const QString currentSubject = currentListText(*subjectListWidget);
        subjectListWidget->clear();

        QStringList subjectItems;
        const QString currentStudent = currentListText(studentListWidget);

        if (!currentStudent.isEmpty())
        {
            subjectItems =
                subjectNamesForStudent(
                    currentListText(gradeListWidget),
                    currentStudent);
        }

        if (subjectItems.isEmpty())
        {
            subjectItems = subjects;
        }

        for (const QString &subject : subjectItems)
        {
            const QString subjectText = subject.trimmed();

            if (!subjectText.isEmpty() &&
                subjectListWidget->findItems(subjectText, Qt::MatchExactly).isEmpty())
            {
                subjectListWidget->addItem(subjectText);
            }
        }

        const QList<QListWidgetItem *> matches =
            subjectListWidget->findItems(currentSubject, Qt::MatchExactly);

        if (!matches.isEmpty())
        {
            subjectListWidget->setCurrentItem(matches.first());
        }
    };

    auto updateStudentNames = [&]()
    {
        const QString currentStudent = currentListText(studentListWidget);
        studentListWidget.clear();
        const QString currentGrade = currentListText(gradeListWidget);

        for (const GradeStudents &gradeStudents : allStudents)
        {
            if (gradeStudents.Grade != currentGrade)
            {
                continue;
            }

            for (const StudentData &student : gradeStudents.students)
            {
                const QString name = student.Name.trimmed();

                if (!name.isEmpty())
                {
                    studentListWidget.addItem(name);
                }
            }

            break;
        }

        const QList<QListWidgetItem *> matches =
            studentListWidget.findItems(currentStudent, Qt::MatchExactly);

        if (!matches.isEmpty())
        {
            studentListWidget.setCurrentItem(matches.first());
        }
        else if (!guidanceReport && studentListWidget.count() > 0)
        {
            studentListWidget.setCurrentRow(0);
        }

        updateSubjectNames();
    };

    auto updateMaterialNames = [&]()
    {
        if (materialListWidget == nullptr)
        {
            return;
        }

        materialListWidget->clear();

        for (const QString &material :
             materialNamesForStudentSubject(
                 currentListText(gradeListWidget),
                 currentListText(studentListWidget),
                 currentListText(*subjectListWidget)))
        {
            const QString materialName = material.trimmed();

            if (materialName.isEmpty())
            {
                continue;
            }

            auto *item = new QListWidgetItem(materialName, materialListWidget);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
        }

        if (materialListWidget->count() == 0)
        {
            auto *item = new QListWidgetItem("登録教材なし", materialListWidget);
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
        }
    };

    if (!guidanceReport && gradeListWidget.count() > 0)
    {
        gradeListWidget.setCurrentRow(0);
    }

    updateStudentNames();
    updateSubjectNames();
    updateMaterialNames();

    connect(
        &gradeListWidget,
        &QListWidget::itemSelectionChanged,
        &dialog,
        [&]()
        {
            updateStudentNames();
            updateMaterialNames();
        });
    connect(
        &studentListWidget,
        &QListWidget::itemSelectionChanged,
        &dialog,
        [&]()
        {
            updateSubjectNames();
            updateMaterialNames();
        });

    connect(
        subjectListWidget,
        &QListWidget::itemSelectionChanged,
        &dialog,
        [&]()
        {
            updateMaterialNames();
        });

    formLayout.addRow("学年", &gradeListWidget);
    formLayout.addRow("生徒名", &studentListWidget);

    formLayout.addRow("教科", subjectListWidget);

    if (materialListWidget != nullptr)
    {
        materialListWidget->setMinimumHeight(110);
        formLayout.addRow("教材", materialListWidget);
    }

    if (showDateRange)
    {
        formLayout.addRow("開始日", &startDateEdit);
        formLayout.addRow("終了日", &endDateEdit);
    }

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        &dialog);
    formLayout.addRow(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &dialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &dialog,
        &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
    {
        return std::nullopt;
    }

    if (currentListText(studentListWidget).isEmpty() && !guidanceReport)
    {
        QMessageBox::information(this, title, "生徒を選択してください。");
        return std::nullopt;
    }

    StudentSubjectSelection selection;
    selection.grade = currentListText(gradeListWidget);
    selection.studentName = currentListText(studentListWidget);
    selection.subjectName = currentListText(*subjectListWidget);
    if (materialListWidget)
    {
        for (int i = 0; i < materialListWidget->count(); ++i)
        {
            const auto *item = materialListWidget->item(i);
            if (item && item->checkState() == Qt::Checked) selection.materialNames.append(item->text().trimmed());
        }
    }
    if (showDateRange)
    {
        selection.startDate = startDateEdit.date();
        selection.endDate = endDateEdit.date();
    }
    return selection;
}

// 指定日より後にある生徒の最初の授業を探す
bool MainWindow::findNextLessonForStudent(
    const LessonRecord &baseLesson,
    LessonRecord *nextLesson) const
{
    const QDate startMonday = mondayOf(baseLesson.date);

    for (int weekOffset = 0; weekOffset < 8; ++weekOffset)
    {
        const QDate targetMonday = startMonday.addDays(weekOffset * 7);
        QVector<QVector<TeacherColumn>> loadedSchedule;
        QDate fileMonday;
        QStringList loadedDays = days;
        QStringList loadedPeriods = periods;

        if (targetMonday == scheduleMonday)
        {
            loadedSchedule = schedule;
            fileMonday = scheduleMonday;
        }
        else if (!loadScheduleDataFromFile(
                     targetMonday,
                     &fileMonday,
                     &loadedSchedule,
                     &loadedDays,
                     &loadedPeriods))
        {
            continue;
        }

        QVector<LessonRecord> entries =
            scheduleEntriesFor(fileMonday, loadedSchedule, loadedDays, loadedPeriods);
        std::sort(entries.begin(), entries.end(), lessonRecordLess);

        for (const LessonRecord &entry : entries)
        {
            if (entry.studentGrade != baseLesson.studentGrade ||
                entry.studentName != baseLesson.studentName)
            {
                continue;
            }

            const bool laterDate = entry.date > baseLesson.date;
            const bool laterPeriod =
                entry.date == baseLesson.date &&
                entry.periodIndex > baseLesson.periodIndex;

            if (!laterDate && !laterPeriod)
            {
                continue;
            }

            if (nextLesson != nullptr)
            {
                *nextLesson = entry;
            }

            return true;
        }
    }

    return false;
}

// 指定日より後で最初に授業がある日の全授業を返す
QVector<LessonRecord> MainWindow::nextLessonsForStudentOnNextDate(
    const LessonRecord &baseLesson) const
{
    LessonRecord firstNextLesson;

    if (!findNextLessonForStudent(baseLesson, &firstNextLesson))
    {
        return {};
    }

    QVector<QVector<TeacherColumn>> loadedSchedule;
    QDate fileMonday;
    QStringList loadedDays = days;
    QStringList loadedPeriods = periods;
    const QDate targetMonday = mondayOf(firstNextLesson.date);

    if (targetMonday == scheduleMonday)
    {
        loadedSchedule = schedule;
        fileMonday = scheduleMonday;
    }
    else if (!loadScheduleDataFromFile(
                 targetMonday,
                 &fileMonday,
                 &loadedSchedule,
                 &loadedDays,
                 &loadedPeriods))
    {
        return {};
    }

    QVector<LessonRecord> entries =
        scheduleEntriesFor(fileMonday, loadedSchedule, loadedDays, loadedPeriods);
    std::sort(entries.begin(), entries.end(), lessonRecordLess);

    QVector<LessonRecord> nextDateLessons;

    for (const LessonRecord &entry : entries)
    {
        if (entry.studentGrade != baseLesson.studentGrade ||
            entry.studentName != baseLesson.studentName ||
            entry.date != firstNextLesson.date)
        {
            continue;
        }

        const bool laterDate = entry.date > baseLesson.date;
        const bool laterPeriod =
            entry.date == baseLesson.date &&
            entry.periodIndex > baseLesson.periodIndex;

        if (laterDate || laterPeriod)
        {
            nextDateLessons.append(entry);
        }
    }

    return nextDateLessons;
}

// 指定日より後にある生徒の同じ教科の最初の授業を探す
bool MainWindow::findNextLessonForStudentSubject(
    const LessonRecord &baseLesson,
    LessonRecord *nextLesson) const
{
    const QDate startMonday = mondayOf(baseLesson.date);

    for (int weekOffset = 0; weekOffset < 8; ++weekOffset)
    {
        const QDate targetMonday = startMonday.addDays(weekOffset * 7);
        QVector<QVector<TeacherColumn>> loadedSchedule;
        QDate fileMonday;
        QStringList loadedDays = days;
        QStringList loadedPeriods = periods;

        if (targetMonday == scheduleMonday)
        {
            loadedSchedule = schedule;
            fileMonday = scheduleMonday;
        }
        else if (!loadScheduleDataFromFile(
                     targetMonday,
                     &fileMonday,
                     &loadedSchedule,
                     &loadedDays,
                     &loadedPeriods))
        {
            continue;
        }

        QVector<LessonRecord> entries =
            scheduleEntriesFor(fileMonday, loadedSchedule, loadedDays, loadedPeriods);
        std::sort(entries.begin(), entries.end(), lessonRecordLess);

        for (const LessonRecord &entry : entries)
        {
            if (entry.studentGrade != baseLesson.studentGrade ||
                entry.studentName != baseLesson.studentName ||
                entry.subject != baseLesson.subject)
            {
                continue;
            }

            const bool laterDate = entry.date > baseLesson.date;
            const bool laterPeriod =
                entry.date == baseLesson.date &&
                entry.periodIndex > baseLesson.periodIndex;

            if (!laterDate && !laterPeriod)
            {
                continue;
            }

            if (nextLesson != nullptr)
            {
                *nextLesson = entry;
            }

            return true;
        }
    }

    return false;
}

// 現在の時間割から生徒予定表の文字列を作る
QString MainWindow::studentScheduleText(
    const QString &grade,
    const QString &studentName,
    const QString &subjectName) const
{
    return studentScheduleTextForEntries(
        scheduleEntries(),
        grade,
        studentName,
        subjectName,
        scheduleMonday,
        scheduleMonday.addDays(6));
}

// 指定期間の時間割ファイルから生徒予定表の文字列を作る
QString MainWindow::studentScheduleText(
    const QString &grade,
    const QString &studentName,
    const QString &subjectName,
    const QDate &startDate,
    const QDate &endDate) const
{
    if (!startDate.isValid() || !endDate.isValid() || startDate > endDate)
    {
        return QString();
    }

    QVector<LessonRecord> entries;

    for (QDate weekMonday = mondayOf(startDate);
         weekMonday <= endDate;
         weekMonday = weekMonday.addDays(7))
    {
        QVector<QVector<TeacherColumn>> loadedSchedule;
        QDate loadedMonday;
        QStringList loadedDays = days;
        QStringList loadedPeriods = periods;

        if (weekMonday == scheduleMonday)
        {
            loadedSchedule = schedule;
            loadedMonday = scheduleMonday;
        }
        else if (!loadScheduleDataFromFile(
                     weekMonday,
                     &loadedMonday,
                     &loadedSchedule,
                     &loadedDays,
                     &loadedPeriods))
        {
            continue;
        }

        for (const LessonRecord &entry :
             scheduleEntriesFor(
                 loadedMonday,
                 loadedSchedule,
                 loadedDays,
                 loadedPeriods))
        {
            if (entry.date >= startDate && entry.date <= endDate)
            {
                entries.append(entry);
            }
        }
    }

    return studentScheduleTextForEntries(
        entries,
        grade,
        studentName,
        subjectName,
        startDate,
        endDate);
}

// 単独出力も同じ文面生成処理を使う。
QString MainWindow::studentScheduleTextForEntries(QVector<LessonRecord> entries, const QString &grade,
                                                 const QString &studentName, const QString &subjectName,
                                                 const QDate &startDate, const QDate &endDate) const
{
    return studentScheduleTextForEntries(std::move(entries), {{grade, studentName}}, subjectName, startDate, endDate);
}

// 対象生徒ごとの授業行をまとめ、1通分の冒頭文と締めを付ける。
QString MainWindow::studentScheduleTextForEntries(QVector<LessonRecord> entries,
                                                 const QList<StudentSchedule::Student> &students,
                                                 const QString &subjectName,
                                                 const QDate &startDate, const QDate &endDate) const
{
    std::sort(entries.begin(), entries.end(), lessonRecordLess);

    QList<QPair<QString, QString>> sections;
    for (const auto &[grade, studentName] : students)
    {
        const QStringList lines = StudentSchedule::lines(entries, grade, studentName, subjectName);
        if (!lines.isEmpty())
            sections.append({studentNameWithHonorific(grade, studentName, false), lines.join('\n')});
    }
    return studentScheduleTemplate.render(sections, startDate, endDate);
}

// 授業記録から講師予定表の時限別ブロックを作る
QVector<TeacherScheduleBlock> MainWindow::teacherScheduleBlocks(
    const QString &teacherName,
    const QDate &date,
    bool includeEmptySlots) const
{
    QVector<QVector<TeacherColumn>> loadedSchedule;
    QDate loadedMonday;
    QStringList loadedDays = days;
    QStringList loadedPeriods = periods;
    const QDate targetMonday = mondayOf(date);

    if (!date.isValid())
    {
        return {};
    }

    if (targetMonday == scheduleMonday)
    {
        loadedSchedule = schedule;
        loadedMonday = scheduleMonday;
    }
    else if (!loadScheduleDataFromFile(
                 targetMonday,
                 &loadedMonday,
                 &loadedSchedule,
                 &loadedDays,
                 &loadedPeriods))
    {
        return {};
    }

    QVector<LessonRecord> entries =
        scheduleEntriesFor(loadedMonday, loadedSchedule, loadedDays, loadedPeriods);
    std::sort(entries.begin(), entries.end(), lessonRecordLess);

    QVector<LessonRecord> teacherEntries;

    for (const LessonRecord &entry : entries)
    {
        if (entry.date == date && entry.teacherName == teacherName)
        {
            teacherEntries.append(entry);
        }
    }

    QVector<TeacherScheduleBlock> blocks;

    if (includeEmptySlots)
    {
        const QStringList calendarDays = {"月", "火", "水", "木", "金", "土", "日"};
        const int dayIndex = loadedDays.indexOf(calendarDays.value(date.dayOfWeek() - 1));
        bool foundTeacherColumn = false;

        if (dayIndex >= 0 && dayIndex < loadedSchedule.size())
        {
            const QVector<TeacherColumn> &daySchedule = loadedSchedule[dayIndex];

            for (int teacherIndex = 0; teacherIndex < daySchedule.size(); ++teacherIndex)
            {
                if (daySchedule[teacherIndex].teacherName.trimmed() != teacherName.trimmed())
                {
                    continue;
                }

                foundTeacherColumn = true;

                for (int periodIndex = 0; periodIndex < loadedPeriods.size(); ++periodIndex)
                {
                    TeacherScheduleBlock block;
                    block.date = date;
                    block.day = loadedDays.value(dayIndex);
                    block.period = loadedPeriods.value(periodIndex);
                    block.teacherIndex = teacherIndex;
                    block.periodIndex = periodIndex;

                    for (const LessonRecord &entry : teacherEntries)
                    {
                        if (entry.teacherIndex == teacherIndex &&
                            entry.periodIndex == periodIndex)
                        {
                            block.entries.append(entry);
                        }
                    }

                    blocks.append(block);
                }
            }
        }

        if (!foundTeacherColumn)
        {
            for (int periodIndex = 0; periodIndex < loadedPeriods.size(); ++periodIndex)
            {
                TeacherScheduleBlock block;
                block.date = date;
                block.day = loadedDays.value(dayIndex);
                block.period = loadedPeriods.value(periodIndex);
                block.periodIndex = periodIndex;
                blocks.append(block);
            }
        }

        return blocks;
    }

    QString previousKey;

    for (const LessonRecord &entry : teacherEntries)
    {
        const QString key =
            QString("%1|%2").arg(entry.teacherIndex).arg(entry.periodIndex);

        if (blocks.isEmpty() || key != previousKey)
        {
            TeacherScheduleBlock block;
            block.date = entry.date;
            block.day = entry.day;
            block.period = entry.period;
            block.teacherIndex = entry.teacherIndex;
            block.periodIndex = entry.periodIndex;
            blocks.append(block);
            previousKey = key;
        }

        blocks.last().entries.append(entry);
    }

    return blocks;
}

// 指定講師・日付の予定表をコピー用文字列へ変換する
QString MainWindow::teacherScheduleText(
    const QString &teacherName,
    const QDate &weekMonday) const
{
    QVector<LessonRecord> entries = scheduleEntries();
    std::sort(entries.begin(), entries.end(), lessonRecordLess);

    QStringList lines;
    const QDate monday = mondayOf(weekMonday);
    const QDate sunday = monday.addDays(6);

    lines << "お疲れ様です。";
    lines << QString("%1先生の授業の予定についてお伝えします。").arg(teacherName);

    bool found = false;
    QDate currentDate;

    for (const LessonRecord &entry : entries)
    {
        if (entry.teacherName != teacherName ||
            entry.date < monday ||
            entry.date > sunday)
        {
            continue;
        }

        found = true;

        if (entry.date != currentDate)
        {
            if (currentDate.isValid())
            {
                lines << "";
            }

            currentDate = entry.date;
            lines << QString("%1（%2）")
                         .arg(entry.date.toString("MM/dd"))
                         .arg(scheduleDayNameText(entry.day));
        }

        lines << QString("%1 %2 %3 %4")
                     .arg(entry.period)
                     .arg(entry.studentGrade)
                     .arg(studentNameWithHonorific(
                         entry.studentGrade,
                         entry.studentName,
                         false))
                     .arg(entry.subject.trimmed());
    }

    if (!found)
    {
        lines << "予定が見つかりませんでした。";
    }

    return lines.join('\n');
}

// 講師の日別授業一覧を印刷デバイスへ描画する
void MainWindow::renderTeacherDailyReportForPrint(
    QPrinter *printer,
    const QString &teacherName,
    const QDate &date)
{
    QPainter painter(printer);

    if (!painter.isActive())
    {
        return;
    }

    const auto blocks = teacherScheduleBlocks(teacherName, date, teacherScheduleIncludeEmptySlots != 0);
    TeacherDailyReportPrint::Report report{teacherName, date, {}};
    report.blocks.reserve(blocks.size());

    auto lessonScheduleText = [](
                                  const LessonRecord &entry,
                                  const QString &label,
                                  bool includeDate = true) -> QString
    {
        const QString prefix =
            label.isEmpty()
                ? QString("　　　　　")
                : label + "：";

        if (!includeDate)
        {
            return QString("%1%2 %3")
                .arg(prefix)
                .arg(entry.period)
                .arg(entry.subject.trimmed());
        }

        return QString("%1%2（%3）\n　　　　　%4 %5")
            .arg(prefix)
            .arg(entry.date.toString("M/d"))
            .arg(scheduleDayNameText(entry.day))
            .arg(entry.period)
            .arg(entry.subject.trimmed());
    };

    auto nextLessonText = [this, &lessonScheduleText](const LessonRecord &entry) -> QString
    {
        const QVector<LessonRecord> nextLessons =
            nextLessonsForStudentOnNextDate(entry);
        QStringList lines;

        if (nextLessons.isEmpty())
        {
            lines << "次回予定：";
        }
        else
        {
            for (int i = 0; i < nextLessons.size(); ++i)
            {
                lines << lessonScheduleText(
                    nextLessons[i],
                    i == 0 ? "次回予定" : QString(),
                    i == 0);
            }
        }

        LessonRecord nextSubjectLesson;

        if (findNextLessonForStudentSubject(entry, &nextSubjectLesson))
        {
            lines << lessonScheduleText(nextSubjectLesson, "教科予定");
        }
        else
        {
            lines << "教科予定：";
        }

        return lines.join('\n');
    };

    // 保存週や生徒マスターの検索をここで済ませ、描画には埋める枠と文面だけを渡す。
    for (const TeacherScheduleBlock &block : blocks)
    {
        const int count = block.entries.size();
        if (count >= 2) ++report.oneOnTwoBlockCount;
        else if (count == 1) ++report.oneOnOneBlockCount;

        int slotCount = teacherScheduleIncludeEmptyStudentSlots != 0 ? MaxStudentPerTeacher : 1;
        for (const auto &entry : block.entries) slotCount = qMax(slotCount, entry.studentIndex + 1);
        TeacherDailyReportPrint::Block input{block.period, QVector<std::optional<TeacherDailyReportPrint::Student>>(slotCount)};
        for (const auto &entry : block.entries)
        {
            if (entry.studentGrade.contains("高")) ++report.highSchoolStudentCount;
            const auto *subject = studentSubjectFor(entry.studentGrade, entry.studentName, entry.subject);
            const QString lessonMemo = subject ? subject->lessonMemo.trimmed() : QString();
            const QString nextText = nextLessonText(entry);
            StudentData student;
            const QString studentMemo = findStudentData(entry.studentGrade, entry.studentName, &student)
                ? student.memo.trimmed() : QString();
            input.students[entry.studentIndex] = TeacherDailyReportPrint::Student{
                entry.studentGrade.trimmed(), entry.studentName.trimmed(), entry.subject.trimmed(),
                nextText, studentMemo, lessonMemo};
        }
        report.blocks.append(std::move(input));
    }

    TeacherDailyReportPrint::render(printer, painter, report,
        {teacherScheduleBlocksPerPage, teacherScheduleFontPointSize, teacherScheduleOneLessonPerLine != 0});
}

// 1件分の指導報告書様式を印刷デバイスへ描画する
void MainWindow::renderGuidanceReportFormatForPrint(
    QPrinter *printer,
    const QString &grade,
    const QString &studentName,
    const QString &subjectName,
    const QStringList &materialNames)
{
    const GuidanceReportPrint::Input input{grade, studentNameWithHonorific(grade, studentName, true), subjectName, materialNames};
    const GuidanceReportPrint::Style style{
        guidanceReportTitleFontPointSize, guidanceReportInfoFontPointSize, guidanceReportBoldFontPointSize, guidanceReportTextFontPointSize,
        guidanceReportOuterLineWidth, guidanceReportLineWidth, guidanceReportGridLineWidth,
        guidanceReportTitleColor, guidanceReportInfoColor, guidanceReportBoldTextColor, guidanceReportTextColor,
        guidanceReportOuterLineColor, guidanceReportLineColor, guidanceReportGridLineColor};
    GuidanceReportPrint::render(printer, input, style);
}

// 時間割全体の講師列数を返す
int MainWindow::totalScheduleTeacherColumns() const
{
    int totalTeacherColumns = 0;

    for (const QVector<TeacherColumn> &daySchedule : schedule)
    {
        totalTeacherColumns += daySchedule.size();
    }

    return totalTeacherColumns;
}

// 印刷倍率を反映した時間割の描画領域を返す
QRectF MainWindow::schedulePrintContentRect(QPrinter *printer) const
{
    const QRect pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal dpiScale = qMax(1.0, printer->resolution() / 96.0);
    const int maxSourceWidth = qMax(
        qMax(scheduleVerticalLineWidth, scheduleHorizontalLineWidth),
        qMax(scheduleVerticalSectionLineWidth, scheduleHorizontalSectionLineWidth));
    const qreal lineInset =
        maxSourceWidth * dpiScale * schedulePrintLineWidthPercent / 100.0;
    const qreal margin = 40.0 + lineInset;
    QRectF area = QRectF(pageRect).adjusted(margin, margin, -margin, -margin);
    const qreal sizeScale =
        qBound(50, schedulePrintSizePercent, 100) / 100.0;
    const qreal horizontalPadding =
        area.width() * (1.0 - sizeScale) / 2.0;
    const qreal verticalPadding =
        area.height() * (1.0 - sizeScale) / 2.0;

    return area.adjusted(
        horizontalPadding,
        verticalPadding,
        -horizontalPadding,
        -verticalPadding);
}

// 印刷設定と解像度を反映した罫線幅を返す
qreal MainWindow::schedulePrintLineWidth(QPainter *painter, int width) const
{
    if (width <= 0)
    {
        return 0.0;
    }

    const QPaintDevice *device = painter->device();
    const qreal dpiScale =
        device == nullptr
            ? 1.0
            : qMax(1.0, device->logicalDpiX() / 96.0);

    return width * dpiScale * schedulePrintLineWidthPercent / 100.0;
}

// 印刷濃度を反映した色を返す
QColor MainWindow::schedulePrintColor(const QString &colorName) const
{
    QColor color(colorName);

    if (!color.isValid())
    {
        color = Qt::black;
    }

    return color.darker(qMax(1, schedulePrintDarknessPercent));
}

// 指定領域に収まるよう必要に応じて文字を縮小して描く
void MainWindow::drawSchedulePrintText(
    QPainter *painter,
    const QRectF &rect,
    const QString &text,
    int alignment,
    bool bold) const
{
    const PrintText::Style style{schedulePrintFontPointSize, schedulePrintHeaderFontPointSize,
        schedulePrintAutoShrinkText != 0, schedulePrintColor(scheduleTextColor)};
    PrintText::draw(painter, style, rect, text, alignment, bold);
}

// 時間割印刷セルの背景色を状態に応じて塗る
void MainWindow::fillSchedulePrintCellBackground(
    QPainter *painter,
    const QRectF &rect,
    int tableRow,
    int dayIndex,
    int teacherIndex,
    int periodIndex,
    int studentIndex,
    const LessonData *lesson) const
{
    if (studentIndex >= lessonMaxStudentsAt(dayIndex, teacherIndex, periodIndex))
    {
        painter->fillRect(rect, schedulePrintColor(scheduleOverCapacityCellColor));
        return;
    }

    if (lesson == nullptr ||
        lessonDataIsIncomplete(lesson->studentName, lesson->subject))
    {
        const bool oddDisplayRow = (tableRow + 1) % 2 == 1;
        painter->fillRect(
            rect,
            schedulePrintColor(
                oddDisplayRow
                    ? scheduleOddRowEmptyCellColor
                    : scheduleEmptyCellColor));
        return;
    }

    if ((tableRow + 1) % 2 != 1)
    {
        return;
    }

    painter->fillRect(rect, schedulePrintColor(scheduleOddRowColor));
}

// 時間割印刷の通常線と曜日・時限の区切り線を描く
void MainWindow::drawSchedulePrintLines(
    QPainter *painter,
    const QRectF &rect,
    bool drawRightSection,
    bool drawBottomSection) const
{
    const QColor verticalLineColor =
        schedulePrintColor(scheduleVerticalLineColor);
    const QColor horizontalLineColor =
        schedulePrintColor(scheduleHorizontalLineColor);
    const qreal verticalLineWidth =
        schedulePrintLineWidth(painter, scheduleVerticalLineWidth);
    const qreal horizontalLineWidth =
        schedulePrintLineWidth(painter, scheduleHorizontalLineWidth);

    if (verticalLineWidth > 0)
    {
        const qreal rightX = rect.right() - verticalLineWidth / 2.0;

        if (!drawRightSection)
        {
            painter->setPen(QPen(verticalLineColor, verticalLineWidth));
            painter->drawLine(
                QPointF(rightX, rect.top()),
                QPointF(rightX, rect.bottom()));
        }
    }

    if (horizontalLineWidth > 0)
    {
        const qreal bottomY = rect.bottom() - horizontalLineWidth / 2.0;

        if (!drawBottomSection)
        {
            painter->setPen(QPen(horizontalLineColor, horizontalLineWidth));
            painter->drawLine(
                QPointF(rect.left(), bottomY),
                QPointF(rect.right(), bottomY));
        }
    }

    // 太字化処理、やめたかったら以下ブロックをコメントアウトする。
    
    const QColor verticalSectionLineColor =
        schedulePrintColor(scheduleVerticalSectionLineColor);
    const QColor horizontalSectionLineColor =
        schedulePrintColor(scheduleHorizontalSectionLineColor);
    const qreal verticalSectionLineWidth =
        schedulePrintLineWidth(painter, scheduleVerticalSectionLineWidth);
    const qreal horizontalSectionLineWidth =
        schedulePrintLineWidth(painter, scheduleHorizontalSectionLineWidth);

    if (drawRightSection && verticalSectionLineWidth > 0)
    {
        const qreal rightX = rect.right() - verticalSectionLineWidth / 2.0;

        painter->setPen(QPen(verticalSectionLineColor, verticalSectionLineWidth));
        painter->drawLine(
            QPointF(rightX, rect.top()),
            QPointF(rightX, rect.bottom()));
    }

    if (drawBottomSection && horizontalSectionLineWidth > 0)
    {
        const qreal bottomY = rect.bottom() - horizontalSectionLineWidth / 2.0;

        painter->setPen(QPen(horizontalSectionLineColor, horizontalSectionLineWidth));
        painter->drawLine(
            QPointF(rect.left(), bottomY),
            QPointF(rect.right(), bottomY));
    }

}

// 時間割印刷の曜日・講師ヘッダーを描く
void MainWindow::drawSchedulePrintHeader(
    QPainter *painter,
    const QRectF &area,
    qreal timeColumnWidth,
    qreal teacherColumnWidth,
    qreal dayHeaderHeight,
    qreal teacherHeaderHeight) const
{
    const qreal headerHeight = dayHeaderHeight + teacherHeaderHeight;
    const QRectF timeHeaderRect(
        area.left(),
        area.top(),
        timeColumnWidth,
        headerHeight);

    drawSchedulePrintLines(painter, timeHeaderRect, true, true);
    drawSchedulePrintText(
        painter,
        timeHeaderRect.adjusted(3, 2, -3, -2),
        "時間",
        Qt::AlignCenter,
        true);

    qreal x = area.left() + timeColumnWidth;

    for (int dayIndex = 0; dayIndex < schedule.size(); ++dayIndex)
    {
        const QVector<TeacherColumn> &daySchedule = schedule[dayIndex];

        if (daySchedule.isEmpty())
        {
            continue;
        }

        const qreal dayWidth =
            teacherColumnWidth * daySchedule.size();
        const QRectF dayRect(
            x,
            area.top(),
            dayWidth,
            dayHeaderHeight);
        const QDate date = scheduleMonday.addDays(DataIntegrity::calendarDayOffset(days.value(dayIndex)));
        const QString dayText = QString("%1\t%2")
                                    .arg(date.toString("M/d"))
                                    .arg(days.value(dayIndex));

        drawSchedulePrintLines(painter, dayRect, true, true);
        drawSchedulePrintText(
            painter,
            dayRect.adjusted(3, 2, -3, -2),
            dayText,
            Qt::AlignCenter,
            true);

        for (int teacherIndex = 0;
             teacherIndex < daySchedule.size();
             ++teacherIndex)
        {
            const TeacherColumn &teacher = daySchedule[teacherIndex];
            const bool dayEndColumn =
                teacherIndex == daySchedule.size() - 1;
            const QRectF teacherRect(
                x + teacherColumnWidth * teacherIndex,
                area.top() + dayHeaderHeight,
                teacherColumnWidth,
                teacherHeaderHeight);
            const QString teacherName =
                teacher.teacherName.trimmed().isEmpty()
                    ? "講師未設定"
                    : teacher.teacherName;

            drawSchedulePrintLines(painter, teacherRect, dayEndColumn, true);
            drawSchedulePrintText(
                painter,
                teacherRect.adjusted(3, 2, -3, -2),
                teacherName,
                Qt::AlignCenter,
                true);
        }

        x += dayWidth;
    }
}

// 時間割印刷の時限見出しと授業セルを描く
void MainWindow::drawSchedulePrintBody(
    QPainter *painter,
    const QRectF &area,
    qreal timeColumnWidth,
    qreal teacherColumnWidth,
    qreal headerHeight,
    qreal studentRowHeight) const
{
    for (int periodIndex = 0; periodIndex < periods.size(); ++periodIndex)
    {
        const qreal periodTop =
            area.top() +
            headerHeight +
            studentRowHeight * MaxStudentPerTeacher * periodIndex;
        const QRectF timeRect(
            area.left(),
            periodTop,
            timeColumnWidth,
            studentRowHeight * MaxStudentPerTeacher);

        drawSchedulePrintLines(painter, timeRect, true, true);
        drawSchedulePrintText(
            painter,
            timeRect.adjusted(3, 2, -3, -2),
            periods[periodIndex],
            Qt::AlignCenter);

        for (int studentIndex = 0;
             studentIndex < MaxStudentPerTeacher;
             ++studentIndex)
        {
            const int tableRow =
                tableRowOf(periodIndex, studentIndex);
            const bool periodEndRow =
                studentIndex == MaxStudentPerTeacher - 1;
            const qreal y =
                periodTop + studentRowHeight * studentIndex;
            qreal x = area.left() + timeColumnWidth;

            for (int dayIndex = 0; dayIndex < schedule.size(); ++dayIndex)
            {
                const QVector<TeacherColumn> &daySchedule = schedule[dayIndex];

                for (int teacherIndex = 0;
                     teacherIndex < daySchedule.size();
                     ++teacherIndex)
                {
                    const TeacherColumn &teacher = daySchedule[teacherIndex];
                    const bool dayEndColumn =
                        teacherIndex == daySchedule.size() - 1;
                    const QRectF cellRect(
                        x,
                        y,
                        teacherColumnWidth,
                        studentRowHeight);

                    QString text;
                    const LessonData *lesson = nullptr;

                    if (periodIndex < teacher.lessons.size() &&
                        studentIndex < teacher.lessons[periodIndex].size())
                    {
                        lesson = &teacher.lessons[periodIndex][studentIndex];
                        text = cellTextFromData(*lesson);
                    }

                    fillSchedulePrintCellBackground(
                        painter,
                        cellRect,
                        tableRow,
                        dayIndex,
                        teacherIndex,
                        periodIndex,
                        studentIndex,
                        lesson);
                    drawSchedulePrintLines(
                        painter,
                        cellRect,
                        dayEndColumn,
                        periodEndRow);

                    drawSchedulePrintText(
                        painter,
                        cellRect.adjusted(5, 4, -5, -4),
                        text,
                        Qt::AlignLeft | Qt::AlignVCenter);

                    x += teacherColumnWidth;
                }
            }
        }
    }
}
