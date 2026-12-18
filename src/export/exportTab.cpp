#include "mainwindow.h"
#include "pdfoutputsettings.h"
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
#include <numeric>

namespace
{
    // 給与明細の1日分の集計データ
    struct SalaryDaySummary
    {
        int oneOnTwoCount = 0;
        int oneOnOneCount = 0;
        int highSchoolAllowanceCount = 0;
        int businessPay = 0;
        int transportPay = 0;

        // 指定単価からその日の給与合計を計算する
        int total(
            int oneOnTwoRate,
            int oneOnOneRate,
            int highSchoolAllowance) const
        {
            return oneOnTwoCount * oneOnTwoRate +
                   oneOnOneCount * oneOnOneRate +
                   highSchoolAllowanceCount * highSchoolAllowance +
                   businessPay +
                   transportPay;
        }
    };

    // 金額を日本語ロケールの桁区切り表記に変換する
    QString moneyText(int amount)
    {
        return QLocale(QLocale::Japanese, QLocale::Japan).toString(amount);
    }

    // 曜日名の末尾に必要なら「曜日」を補う
    QString dayNameText(const QString &day)
    {
        const QString trimmed = day.trimmed();

        if (trimmed.isEmpty() || trimmed.endsWith("曜日"))
        {
            return trimmed;
        }

        return trimmed + "曜日";
    }

    // ファイル名に使用できない文字を置換し、空なら既定名を返す
    QString fileNameComponent(QString text)
    {
        for (const QChar character : QStringLiteral("\\/:*?\"<>|"))
        {
            text.replace(character, '_');
        }

        text = text.trimmed();
        return text.isEmpty() ? QStringLiteral("講師") : text;
    }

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

// 時間割と講師設定から対象月の日別給与データを作る
QVector<TeacherDailyPayData> MainWindow::salaryDailyPayDefaults(
    const QString &teacherName,
    const QDate &month) const
{
    TeacherData teacher;
    teacher.name = teacherName;
    teacher.oneOnTwoRate = defaultSalaryOneOnTwoRate;
    teacher.oneOnOneRate = defaultSalaryOneOnOneRate;
    teacher.transportPay = defaultSalaryTransportPay;
    teacher.highSchoolAllowance = defaultSalaryHighSchoolAllowance;
    findTeacherData(teacherName, &teacher);

    const QDate monthStart(month.year(), month.month(), 1);
    const QDate monthEnd(month.year(), month.month(), month.daysInMonth());
    QMap<QDate, SalaryDaySummary> summaries;

    for (QDate day = monthStart; day <= monthEnd; day = day.addDays(1))
    {
        summaries.insert(day, SalaryDaySummary());
    }

    QDate weekMonday = mondayOf(monthStart);

    while (weekMonday <= monthEnd)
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
            if (QFile::exists(scheduleFilePath(weekMonday))) { return {}; }
            weekMonday = weekMonday.addDays(7);
            continue;
        }

        QMap<QString, QVector<LessonRecord>> lessonSlots;

        for (const LessonRecord &entry :
             scheduleEntriesFor(loadedMonday, loadedSchedule, loadedDays, loadedPeriods))
        {
            if (entry.teacherName != teacherName ||
                entry.date < monthStart ||
                entry.date > monthEnd ||
                lessonDataIsIncomplete(entry.studentName, entry.subject))
            {
                continue;
            }

            const QString key = QString("%1|%2|%3")
                                    .arg(entry.date.toString("yyyyMMdd"))
                                    .arg(entry.teacherIndex)
                                    .arg(entry.periodIndex);
            lessonSlots[key].append(entry);
        }

        for (const QVector<LessonRecord> &slotEntries : lessonSlots)
        {
            if (slotEntries.isEmpty())
            {
                continue;
            }

            SalaryDaySummary &summary = summaries[slotEntries.first().date];

            if (slotEntries.size() >= 2)
            {
                ++summary.oneOnTwoCount;
            }
            else
            {
                ++summary.oneOnOneCount;
            }

            for (const LessonRecord &entry : slotEntries)
            {
                if (entry.studentGrade.contains("高"))
                {
                    ++summary.highSchoolAllowanceCount;
                }
            }
        }

        weekMonday = weekMonday.addDays(7);
    }

    QMap<QDate, TeacherDailyPayData> dailyPayByDate;

    for (QMap<QDate, SalaryDaySummary>::const_iterator it = summaries.cbegin();
         it != summaries.cend();
         ++it)
    {
        TeacherDailyPayData dailyPay;
        dailyPay.teacherName = teacherName;
        dailyPay.date = it.key();
        dailyPay.lessonCount = it.value().oneOnTwoCount + it.value().oneOnOneCount;
        dailyPay.highSchoolStudentCount = it.value().highSchoolAllowanceCount;
        dailyPay.businessPay = 0;
        dailyPay.transportPay = dailyPay.lessonCount > 0 ? teacher.transportPay : 0;
        dailyPayByDate.insert(dailyPay.date, dailyPay);
    }

    QVector<TeacherDailyPayData> result;

    for (QMap<QDate, TeacherDailyPayData>::const_iterator it = dailyPayByDate.cbegin();
         it != dailyPayByDate.cend();
         ++it)
    {
        result.append(it.value());
    }

    return result;
}

// 対象月の高校生人数・業務給・交通費を日別に編集する
bool MainWindow::editSalaryDailyPays(
    const QString &teacherName,
    const QDate &month,
    QVector<TeacherDailyPayData> *dailyPays)
{
    if (dailyPays == nullptr)
    {
        return false;
    }

    if (!validateSalarySources(teacherName, month)) return false;
    QVector<TeacherDailyPayData> editedPays = salaryDailyPayDefaults(teacherName, month);
    if (editedPays.isEmpty()) return false;

    QDialog dialog(this);
    dialog.setWindowTitle("日別の業務給・交通費");
    dialog.resize(720, 640);

    QVBoxLayout dialogLayout(&dialog);
    QLabel description(
        QString("%1 / %2年%3月").arg(teacherName).arg(month.year()).arg(month.month()),
        &dialog);
    dialogLayout.addWidget(&description);

    QTableWidget table(editedPays.size(), 5, &dialog);
    table.setHorizontalHeaderLabels({"日付", "授業数", "高校生人数", "業務給", "交通費"});
    table.verticalHeader()->setVisible(false);
    table.setAlternatingRowColors(true);
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table.horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    table.horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);

    const QLocale japanese(QLocale::Japanese, QLocale::Japan);

    for (int row = 0; row < editedPays.size(); ++row)
    {
        const TeacherDailyPayData &dailyPay = editedPays[row];
        auto *dateItem = new QTableWidgetItem(
            japanese.toString(dailyPay.date, "M/d (ddd)"));
        auto *lessonCountItem =
            new QTableWidgetItem(QString::number(dailyPay.lessonCount));
        dateItem->setFlags(dateItem->flags() & ~Qt::ItemIsEditable);
        lessonCountItem->setFlags(lessonCountItem->flags() & ~Qt::ItemIsEditable);
        table.setItem(row, 0, dateItem);
        table.setItem(row, 1, lessonCountItem);

        auto *highSchoolInput = new QSpinBox(&table);
        highSchoolInput->setRange(0, 99);
        highSchoolInput->setValue(dailyPay.highSchoolStudentCount);
        table.setCellWidget(row, 2, highSchoolInput);

        auto *businessPayInput = new QSpinBox(&table);
        businessPayInput->setRange(0, 999999);
        businessPayInput->setSuffix(" 円");
        businessPayInput->setValue(dailyPay.businessPay);
        table.setCellWidget(row, 3, businessPayInput);

        auto *transportPayInput = new QSpinBox(&table);
        transportPayInput->setRange(0, 999999);
        transportPayInput->setSuffix(" 円");
        transportPayInput->setValue(dailyPay.transportPay);
        table.setCellWidget(row, 4, transportPayInput);
    }

    dialogLayout.addWidget(&table);

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        &dialog);
    dialogLayout.addWidget(&buttonBox);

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
        return false;
    }

    for (int row = 0; row < editedPays.size(); ++row)
    {
        auto *highSchoolInput =
            qobject_cast<QSpinBox *>(table.cellWidget(row, 2));
        auto *businessPayInput =
            qobject_cast<QSpinBox *>(table.cellWidget(row, 3));
        auto *transportPayInput =
            qobject_cast<QSpinBox *>(table.cellWidget(row, 4));

        if (highSchoolInput != nullptr)
        {
            editedPays[row].highSchoolStudentCount = highSchoolInput->value();
        }

        if (businessPayInput != nullptr)
        {
            editedPays[row].businessPay = businessPayInput->value();
        }

        if (transportPayInput != nullptr)
        {
            editedPays[row].transportPay = transportPayInput->value();
        }
    }

    *dailyPays = editedPays;
    return true;
}

#if 0
// 給与明細の入力処理を印刷とPDF出力で共用する前の実装。
void MainWindow::showSalaryStatementPrintPreview()
{
    updateCell();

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
        QMessageBox::information(this, "給与明細書", "講師が登録されていません。");
        return;
    }

    QDialog optionDialog(this);
    optionDialog.setWindowTitle("給与明細書");

    QFormLayout formLayout(&optionDialog);

    QComboBox teacherComboBox(&optionDialog);
    teacherComboBox.addItems(teacherNames);

    const QString currentTeacher = ui->teacherComboBox->currentText().trimmed();
    const int currentIndex = teacherComboBox.findText(currentTeacher);

    if (currentIndex >= 0)
    {
        teacherComboBox.setCurrentIndex(currentIndex);
    }

    const QDate defaultMonth = QDate::currentDate().addMonths(-1);
    QComboBox yearComboBox(&optionDialog);
    QComboBox monthComboBox(&optionDialog);

    for (int year = defaultMonth.year() - 1; year <= defaultMonth.year() + 1; ++year)
    {
        yearComboBox.addItem(QString::number(year), year);
    }

    for (int month = 1; month <= 12; ++month)
    {
        monthComboBox.addItem(QString("%1月").arg(month), month);
    }

    yearComboBox.setCurrentIndex(yearComboBox.findData(defaultMonth.year()));
    monthComboBox.setCurrentIndex(monthComboBox.findData(defaultMonth.month()));

    QStringList deductionHeaders = {
        "住民税", "所得税", "厚生年金", "健康保険", "雇用保険"};
    QVector<QSpinBox *> deductionInputs;

    formLayout.addRow("講師", &teacherComboBox);
    formLayout.addRow("対象年", &yearComboBox);
    formLayout.addRow("対象月", &monthComboBox);

    for (const QString &header : deductionHeaders)
    {
        auto *spinBox = new QSpinBox(&optionDialog);
        spinBox->setRange(0, 999999);
        spinBox->setSuffix(" 円");
        spinBox->setValue(0);
        deductionInputs.append(spinBox);
        formLayout.addRow(header, spinBox);
    }

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        &optionDialog);
    formLayout.addRow(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &optionDialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &optionDialog,
        &QDialog::reject);

    if (optionDialog.exec() != QDialog::Accepted)
    {
        return;
    }

    const QString teacherName = teacherComboBox.currentText().trimmed();

    if (teacherName.isEmpty())
    {
        return;
    }

    const QDate month =
        QDate(
            yearComboBox.currentData().toInt(),
            monthComboBox.currentData().toInt(),
            1);

    if (!month.isValid())
    {
        QMessageBox::warning(this, "給与明細書", "対象月の形式が正しくありません。");
        return;
    }

    QVector<int> deductions;

    for (const QSpinBox *spinBox : deductionInputs)
    {
        deductions.append(spinBox->value());
    }

    QVector<TeacherDailyPayData> dailyPays;

    if (!editSalaryDailyPays(teacherName, month, &dailyPays))
    {
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("給与支払明細書");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("給与支払明細書 - 印刷プレビュー");

    connect(
        &preview,
        &QPrintPreviewDialog::paintRequested,
        this,
        [this, teacherName, month, deductions, dailyPays](QPrinter *previewPrinter)
        {
            renderSalaryStatementForPrint(
                previewPrinter,
                teacherName,
                month,
                deductions,
                dailyPays);
        });

    preview.exec();
}
#endif

// 給与明細の講師・対象月・日別調整額を選択する
bool MainWindow::selectSalaryStatementData(
    QString *teacherName,
    QDate *month,
    QVector<int> *deductions,
    QVector<TeacherDailyPayData> *dailyPays)
{
    if (teacherName == nullptr || month == nullptr ||
        deductions == nullptr || dailyPays == nullptr)
    {
        return false;
    }

    if (!updateCell()) return false;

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
        QMessageBox::information(this, "給与明細書", "講師が登録されていません。");
        return false;
    }

    QDialog optionDialog(this);
    optionDialog.setWindowTitle("給与明細書");
    QFormLayout formLayout(&optionDialog);

    QComboBox teacherComboBox(&optionDialog);
    teacherComboBox.addItems(teacherNames);

    const QString currentTeacher = ui->teacherComboBox->currentText().trimmed();
    const int currentIndex = teacherComboBox.findText(currentTeacher);

    if (currentIndex >= 0)
    {
        teacherComboBox.setCurrentIndex(currentIndex);
    }

    const QDate defaultMonth = QDate::currentDate().addMonths(-1);
    QComboBox yearComboBox(&optionDialog);
    QComboBox monthComboBox(&optionDialog);

    for (int year = defaultMonth.year() - 1; year <= defaultMonth.year() + 1; ++year)
    {
        yearComboBox.addItem(QString::number(year), year);
    }

    for (int monthNumber = 1; monthNumber <= 12; ++monthNumber)
    {
        monthComboBox.addItem(QString("%1月").arg(monthNumber), monthNumber);
    }

    yearComboBox.setCurrentIndex(yearComboBox.findData(defaultMonth.year()));
    monthComboBox.setCurrentIndex(monthComboBox.findData(defaultMonth.month()));

    const QStringList deductionHeaders = {
        "住民税", "所得税", "厚生年金", "健康保険", "雇用保険"};
    QVector<QSpinBox *> deductionInputs;

    formLayout.addRow("講師", &teacherComboBox);
    formLayout.addRow("対象年", &yearComboBox);
    formLayout.addRow("対象月", &monthComboBox);

    for (const QString &header : deductionHeaders)
    {
        auto *spinBox = new QSpinBox(&optionDialog);
        spinBox->setRange(0, 999999);
        spinBox->setSuffix(" 円");
        deductionInputs.append(spinBox);
        formLayout.addRow(header, spinBox);
    }

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
        &optionDialog);
    formLayout.addRow(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &optionDialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &optionDialog,
        &QDialog::reject);

    if (optionDialog.exec() != QDialog::Accepted)
    {
        return false;
    }

    const QString selectedTeacherName = teacherComboBox.currentText().trimmed();

    if (selectedTeacherName.isEmpty())
    {
        return false;
    }

    const QDate selectedMonth(
        yearComboBox.currentData().toInt(),
        monthComboBox.currentData().toInt(),
        1);

    if (!selectedMonth.isValid())
    {
        QMessageBox::warning(this, "給与明細書", "対象月の形式が正しくありません。");
        return false;
    }

    QVector<int> selectedDeductions;

    for (const QSpinBox *spinBox : deductionInputs)
    {
        selectedDeductions.append(spinBox->value());
    }

    QVector<TeacherDailyPayData> selectedDailyPays;

    if (!editSalaryDailyPays(
            selectedTeacherName,
            selectedMonth,
            &selectedDailyPays))
    {
        return false;
    }

    *teacherName = selectedTeacherName;
    *month = selectedMonth;
    *deductions = selectedDeductions;
    *dailyPays = selectedDailyPays;
    return true;
}

// 選択した講師と月の給与明細プレビューを表示する
void MainWindow::showSalaryStatementPrintPreview()
{
    if (!ensureEditMode("給与明細の出力"))
        return;

    QString teacherName;
    QDate month;
    QVector<int> deductions;
    QVector<TeacherDailyPayData> dailyPays;

    if (!selectSalaryStatementData(
            &teacherName,
            &month,
            &deductions,
            &dailyPays))
    {
        return;
    }

    QPrinter printer(QPrinter::HighResolution);
    printer.setPageLayout(
        QPageLayout(
            QPageSize(QPageSize::A4),
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("給与支払明細書");

    QPrintPreviewDialog preview(&printer, this);
    preview.setWindowTitle("給与支払明細書 - 印刷プレビュー");

    execPrintPreview(preview,
        [this, teacherName, month, deductions, dailyPays](QPrinter *previewPrinter)
        {
            renderSalaryStatementForPrint(
                previewPrinter,
                teacherName,
                month,
                deductions,
                dailyPays);
        });

}

// 選択した講師と月の給与明細をPDFへ出力する
void MainWindow::exportSalaryStatementPdf()
{
    if (!ensureEditMode("給与明細の出力"))
        return;

    QString teacherName;
    QDate month;
    QVector<int> deductions;
    QVector<TeacherDailyPayData> dailyPays;

    if (!selectSalaryStatementData(
            &teacherName,
            &month,
            &deductions,
            &dailyPays))
    {
        return;
    }

    QDir outputDir(lastDialogDirectory("lastSchedulePdfDirectory", resolvedPdfDirectory(schedulePdfOutputDir)));

    if (!outputDir.exists() && !outputDir.mkpath("."))
    {
        QMessageBox::warning(
            this,
            "PDF出力エラー",
            "PDFの保存先フォルダを作成できませんでした。");
        return;
    }

    const QString suggestedFileName =
        QString("%1-%2_%3_給与明細書.pdf")
            .arg(month.year())
            .arg(month.month(), 2, 10, QChar('0'))
            .arg(fileNameComponent(teacherName));
    QString filePath = QFileDialog::getSaveFileName(
        this,
        "給与明細書PDFを保存",
        outputDir.filePath(suggestedFileName),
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
            QPageLayout::Portrait,
            QMarginsF(8, 8, 8, 8)));
    printer.setDocName("給与支払明細書");

    if (!renderPdfToFile(&printer, filePath, [&](QPrinter *target)
    {
        renderSalaryStatementForPrint(target, teacherName, month, deductions, dailyPays);
        return true;
    }))
        return;

    const QString message = "給与明細書PDFを保存しました";
    if (!showPdfOutputLocation({filePath}, message, PdfOutputSettings::OpenAfterExport))
        statusBar()->showMessage(message, 2000);
}

// 生徒と授業を選び、指導報告書の印刷プレビューを表示する
void MainWindow::showGuidanceReportPrintPreview()
{
    QString grade;
    QString studentName;
    QString subjectName;
    QStringList materialNames;

    if (!selectStudentSubject(
            &grade,
            &studentName,
            &subjectName,
            &materialNames,
            "指導報告書",
            true,
            true,
            true))
    {
        return;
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
        [this, grade, studentName, subjectName, materialNames](QPrinter *previewPrinter)
        {
            renderGuidanceReportFormatForPrint(
                previewPrinter,
                grade,
                studentName,
                subjectName,
                materialNames);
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

    QString grade;
    QString studentName;
    QString subjectName;

    if (!selectStudentSubject(
            &grade,
            &studentName,
            &subjectName,
            nullptr,
            "生徒予定表",
            false,
            false,
            false))
    {
        return;
    }

    const QString text =
        studentScheduleText(grade, studentName, subjectName);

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

    QString grade;
    QString studentName;
    QString subjectName;
    QDate startDate = studentScheduleRangeStartDate.isValid()
                          ? studentScheduleRangeStartDate
                          : (scheduleMonday.isValid() ? scheduleMonday : mondayOf(QDate::currentDate()));
    QDate endDate = studentScheduleRangeEndDate.isValid()
                        ? studentScheduleRangeEndDate
                        : startDate.addDays(6);

    if (!selectStudentSubject(
            &grade,
            &studentName,
            &subjectName,
            nullptr,
            "期間指定の生徒予定表",
            false,
            false,
            false,
            &startDate,
            &endDate))
    {
        return;
    }

    studentScheduleRangeStartDate = startDate;
    studentScheduleRangeEndDate = endDate;

    const QString text =
        studentScheduleText(
            grade,
            studentName,
            subjectName,
            startDate,
            endDate);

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
bool MainWindow::selectStudentSubject(
    QString *grade,
    QString *studentName,
    QString *subjectName,
    QStringList *materialNames,
    const QString &title,
    bool requireSubject,
    bool includeMaterial,
    bool allowBlankSelection,
    QDate *startDate,
    QDate *endDate)
{
    bool hasStudents = false;

    for (const GradeStudents &gradeStudents : allStudents)
    {
        if (!gradeStudents.students.isEmpty())
        {
            hasStudents = true;
            break;
        }
    }

    if (!hasStudents && !allowBlankSelection)
    {
        QMessageBox::information(this, title, "生徒が登録されていません。");
        return false;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.resize(520, 420);

    QFormLayout formLayout(&dialog);
    QListWidget gradeListWidget(&dialog);
    QListWidget studentListWidget(&dialog);
    const bool showSubject = subjectName != nullptr || requireSubject || includeMaterial;
    QListWidget *subjectListWidget = showSubject ? new QListWidget(&dialog) : nullptr;
    QListWidget *materialListWidget = includeMaterial ? new QListWidget(&dialog) : nullptr;
    const bool showDateRange = startDate != nullptr && endDate != nullptr;
    const QDate defaultStartDate =
        showDateRange && startDate->isValid()
            ? *startDate
            : (scheduleMonday.isValid() ? scheduleMonday : mondayOf(QDate::currentDate()));
    const QDate defaultEndDate =
        showDateRange && endDate->isValid() && *endDate >= defaultStartDate
            ? *endDate
            : defaultStartDate.addDays(6);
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

    if (subjectListWidget != nullptr)
    {
        subjectListWidget->setMinimumWidth(160);
    }

    auto updateSubjectNames = [&]()
    {
        if (subjectListWidget == nullptr)
        {
            return;
        }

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
        else if (requireSubject && !allowBlankSelection && subjectListWidget->count() > 0)
        {
            subjectListWidget->setCurrentRow(0);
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
        else if (!allowBlankSelection && studentListWidget.count() > 0)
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
                 subjectListWidget != nullptr ? currentListText(*subjectListWidget) : QString()))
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

    if (!allowBlankSelection && gradeListWidget.count() > 0)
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

    if (subjectListWidget != nullptr)
    {
        connect(
            subjectListWidget,
            &QListWidget::itemSelectionChanged,
            &dialog,
            [&]()
            {
                updateMaterialNames();
            });
    }

    formLayout.addRow("学年", &gradeListWidget);
    formLayout.addRow("生徒名", &studentListWidget);

    if (showSubject)
    {
        formLayout.addRow("教科", subjectListWidget);
    }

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
        return false;
    }

    if (currentListText(studentListWidget).isEmpty() && !allowBlankSelection)
    {
        QMessageBox::information(this, title, "生徒を選択してください。");
        return false;
    }

    if (requireSubject &&
        subjectListWidget != nullptr &&
        currentListText(*subjectListWidget).isEmpty() &&
        !allowBlankSelection)
    {
        QMessageBox::information(this, title, "教科を選択してください。");
        return false;
    }

    if (grade != nullptr)
    {
        *grade = currentListText(gradeListWidget);
    }

    if (studentName != nullptr)
    {
        *studentName = currentListText(studentListWidget);
    }

    if (subjectName != nullptr)
    {
        *subjectName =
            subjectListWidget != nullptr
                ? currentListText(*subjectListWidget)
                : QString();
    }

    if (materialNames != nullptr)
    {
        materialNames->clear();

        if (materialListWidget != nullptr)
        {
            for (int i = 0; i < materialListWidget->count(); ++i)
            {
                const QListWidgetItem *item = materialListWidget->item(i);

                if (item != nullptr && item->checkState() == Qt::Checked)
                {
                    materialNames->append(item->text().trimmed());
                }
            }
        }
    }

    if (showDateRange)
    {
        *startDate = startDateEdit.date();
        *endDate = endDateEdit.date();
    }

    return true;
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

// 指定された生徒・教科の授業を、通知で使う日付・時限・教科の行へ変換する。
QStringList MainWindow::studentScheduleLines(const QVector<LessonRecord> &entries, const QString &grade,
                                            const QString &studentName, const QString &subjectName) const
{
    QStringList lines;

    for (const LessonRecord &entry : entries)
    {
        if (!entry.belongsToStudent(grade, studentName))
        {
            continue;
        }

        if (!subjectName.trimmed().isEmpty() &&
            entry.subject != subjectName)
        {
            continue;
        }

        lines << QString("%1 %2 %3 %4")
                     .arg(entry.date.toString("MM/dd"))
                     .arg(dayNameText(entry.day))
                     .arg(entry.period)
                     .arg(entry.subject.trimmed());
    }

    return lines;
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
        const QStringList lines = studentScheduleLines(entries, grade, studentName, subjectName);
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
                         .arg(dayNameText(entry.day));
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

    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(60 * scale, 60 * scale, -60 * scale, -60 * scale);
    const QVector<TeacherScheduleBlock> blocks =
        teacherScheduleBlocks(
            teacherName,
            date,
            teacherScheduleIncludeEmptySlots != 0);
    const int blocksPerPage =
        qBound(1, teacherScheduleBlocksPerPage, 20);
    const int bodyFontSize =
        qBound(5, teacherScheduleFontPointSize, 24);
    int oneOnOneBlockCount = 0;
    int oneOnTwoBlockCount = 0;
    int highSchoolStudentCount = 0;

    for (const TeacherScheduleBlock &block : blocks)
    {
        if (block.entries.isEmpty())
        {
            continue;
        }

        if (block.entries.size() >= 2)
        {
            ++oneOnTwoBlockCount;
        }
        else
        {
            ++oneOnOneBlockCount;
        }

        for (const LessonRecord &entry : block.entries)
        {
            if (entry.studentGrade.contains("高"))
            {
                ++highSchoolStudentCount;
            }
        }
    }

    auto setFont = [&painter](bool bold, int pointSize)
    {
        QFont font = painter.font();
        font.setBold(bold);
        font.setPointSize(pointSize);
        painter.setFont(font);
    };

    auto drawText = [&](const QRectF &rect, const QString &text, int alignment, bool bold = false)
    {
        const QFont previousFont = painter.font();
        const QPen previousPen = painter.pen();
        setFont(bold, bold ? bodyFontSize + 2 : bodyFontSize);
        painter.setPen(Qt::black);
        painter.drawText(
            rect.adjusted(4 * scale, 2 * scale, -4 * scale, -2 * scale),
            alignment | Qt::TextWordWrap,
            text);
        painter.setFont(previousFont);
        painter.setPen(previousPen);
    };

    auto drawPageHeader = [&]()
    {
        const QString dayText =
            dayNameText(QStringList{"月", "火", "水", "木", "金", "土", "日"}.value(date.dayOfWeek() - 1));
        drawText(
            QRectF(area.left(), area.top(), area.width(), 50 * scale),
            QString("%1 授業予定　%2")
                .arg(teacherName)
                .arg(QString("%1（%2）").arg(date.toString("yyyy/MM/dd"), dayText)),
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
    };

    auto lessonScheduleText = [this](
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
            .arg(dayNameText(entry.day))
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

    auto drawStudentSlot =
        [&](const QRectF &rect, const LessonRecord *entry)
    {
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(rect);

        const qreal attendanceWidth = 190 * scale;
        const QRectF infoRect(
            rect.left(),
            rect.top(),
            rect.width() - attendanceWidth,
            rect.height());
        const QRectF attendanceRect(
            infoRect.right(),
            rect.top(),
            attendanceWidth,
            rect.height());
        painter.drawLine(
            QPointF(attendanceRect.left(), attendanceRect.top()),
            QPointF(attendanceRect.left(), attendanceRect.bottom()));

        const QString blank = "　　　";
        QString gradeText = blank;
        QString studentText = blank;
        QString subjectText = blank;
        QString studentMemo;
        QString lessonMemo;
        QString nextText;

        if (entry != nullptr)
        {
            gradeText = entry->studentGrade.trimmed();
            studentText = entry->studentName.trimmed();
            subjectText = entry->subject.trimmed();
            if (const auto *subject = studentSubjectFor(entry->studentGrade, entry->studentName, entry->subject))
            {
                lessonMemo = subject->lessonMemo.trimmed();
            }
            nextText = nextLessonText(*entry);

            StudentData student;

            if (findStudentData(entry->studentGrade, entry->studentName, &student))
            {
                studentMemo = student.memo.trimmed();
            }
        }

        if (gradeText.isEmpty())
        {
            gradeText = blank;
        }

        if (studentText.isEmpty())
        {
            studentText = blank;
        }

        if (subjectText.isEmpty())
        {
            subjectText = blank;
        }

        const QString profileText =
            teacherScheduleOneLessonPerLine != 0
                ? QString("%1\n%2\n%3").arg(gradeText, studentText, subjectText)
                : QString("%1　%2　%3").arg(gradeText, studentText, subjectText);

        drawText(
            infoRect,
            profileText,
            Qt::AlignCenter);

        if (entry != nullptr)
        {
            drawText(
                attendanceRect,
                QString("出席・遅刻（　　）分・欠席\n%1\n生徒メモ：%2\n授業メモ：%3")
                    .arg(nextText)
                    .arg(studentMemo)
                    .arg(lessonMemo),
                Qt::AlignLeft | Qt::AlignTop);
            return;
        }

        drawText(
            attendanceRect,
            "出席・遅刻（　　）分・欠席",
            Qt::AlignLeft | Qt::AlignTop);
    };

    auto drawBlock = [&](const QRectF &blockRect, const TeacherScheduleBlock &block)
    {
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(blockRect);

        const qreal periodWidth = 115 * scale;
        const QRectF periodRect(
            blockRect.left(),
            blockRect.top(),
            periodWidth,
            blockRect.height());
        painter.drawLine(
            QPointF(periodRect.right(), blockRect.top()),
            QPointF(periodRect.right(), blockRect.bottom()));
        drawText(
            periodRect,
            block.period,
            Qt::AlignCenter,
            true);

        const QRectF contentRect =
            blockRect.adjusted(periodWidth, 0, 0, 0);
        int highestStudentIndex = -1;

        for (const LessonRecord &entry : block.entries)
        {
            highestStudentIndex = qMax(highestStudentIndex, entry.studentIndex);
        }

        const int slotCount =
            qMax(
                1,
                teacherScheduleIncludeEmptyStudentSlots != 0
                    ? qMax(MaxStudentPerTeacher, highestStudentIndex + 1)
                    : highestStudentIndex + 1);

        auto entryForStudentSlot = [&](int studentIndex) -> const LessonRecord *
        {
            for (const LessonRecord &entry : block.entries)
            {
                if (entry.studentIndex == studentIndex)
                {
                    return &entry;
                }
            }

            return nullptr;
        };

        if (teacherScheduleOneLessonPerLine != 0)
        {
            const qreal slotWidth = contentRect.width() / slotCount;

            for (int i = 0; i < slotCount; ++i)
            {
                const QRectF slot(
                    contentRect.left() + slotWidth * i,
                    contentRect.top(),
                    i == slotCount - 1
                        ? contentRect.right() - (contentRect.left() + slotWidth * i)
                        : slotWidth,
                    contentRect.height());
                const LessonRecord *entry = entryForStudentSlot(i);
                drawStudentSlot(slot, entry);
            }

            return;
        }

        const qreal slotHeight = contentRect.height() / slotCount;

        for (int i = 0; i < slotCount; ++i)
        {
            const QRectF slot(
                contentRect.left(),
                contentRect.top() + slotHeight * i,
                contentRect.width(),
                i == slotCount - 1
                    ? contentRect.bottom() - (contentRect.top() + slotHeight * i)
                    : slotHeight);
            const LessonRecord *entry = entryForStudentSlot(i);
            drawStudentSlot(slot, entry);
        }
    };

    auto drawFooter = [&](qreal y)
    {
        const qreal footerHeight = 126 * scale;
        const QRectF footer(area.left(), y, area.width(), footerHeight);
        painter.setPen(QPen(Qt::black, 2));
        painter.drawRect(footer);

        const qreal summaryWidth = 230 * scale;
        const QRectF summaryRect(
            footer.right() - summaryWidth,
            footer.top(),
            summaryWidth,
            footer.height());
        const QRectF workRect(
            footer.left(),
            footer.top(),
            footer.width() - summaryWidth,
            footer.height());

        painter.drawLine(
            QPointF(summaryRect.left(), summaryRect.top()),
            QPointF(summaryRect.left(), summaryRect.bottom()));

        drawText(
            QRectF(workRect.left(), workRect.top(), workRect.width(), workRect.height() / 2.0),
            "交通費：通常・なし・変更あり（　　　　　　　）",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        drawText(
            QRectF(workRect.left(), workRect.top() + workRect.height() / 2.0, workRect.width(), workRect.height() / 2.0),
            "その他業務：",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        drawText(
            summaryRect,
            QString("1：1のコマ数：%1\n1：2のコマ数：%2\n高校生人数：%3")
                .arg(oneOnOneBlockCount)
                .arg(oneOnTwoBlockCount)
                .arg(highSchoolStudentCount),
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
    };

    drawPageHeader();

    if (blocks.isEmpty())
    {
        drawText(
            QRectF(area.left(), area.top() + 42 * scale, area.width(), 80 * scale),
            "今日の授業は見つかりませんでした。",
            Qt::AlignCenter);
        drawFooter(area.bottom() - 126 * scale);
        return;
    }

    const qreal headerHeight = 42 * scale;
    const qreal gap = 8 * scale;
    const qreal footerHeight = 132 * scale;
    const qreal blockHeight =
        (area.height() - headerHeight - gap * (blocksPerPage - 1) - footerHeight) /
        blocksPerPage;
    qreal y = area.top() + headerHeight;
    int blockOnPage = 0;

    for (int i = 0; i < blocks.size(); ++i)
    {
        if (blockOnPage >= blocksPerPage)
        {
            printer->newPage();
            drawPageHeader();
            y = area.top() + headerHeight;
            blockOnPage = 0;
        }

        drawBlock(QRectF(area.left(), y, area.width(), blockHeight), blocks[i]);
        y += blockHeight + gap;
        ++blockOnPage;
    }

    if (y + footerHeight > area.bottom())
    {
        printer->newPage();
        drawPageHeader();
        y = area.top() + headerHeight;
    }

    drawFooter(y);
}

// 講師の月間給与明細を印刷デバイスへ描画する
void MainWindow::renderSalaryStatementForPrint(
    QPrinter *printer,
    const QString &teacherName,
    const QDate &month,
    const QVector<int> &deductions,
    const QVector<TeacherDailyPayData> &dailyPays)
{
    if (!validateSalarySources(teacherName, month)) { printer->abort(); return; }
    QPainter painter(printer);

    if (!painter.isActive())
    {
        return;
    }

    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(
        50 * scale,
        45 * scale,
        -50 * scale,
        -45 * scale);
    TeacherData teacher;
    teacher.name = teacherName;
    teacher.oneOnTwoRate = defaultSalaryOneOnTwoRate;
    teacher.oneOnOneRate = defaultSalaryOneOnOneRate;
    teacher.transportPay = defaultSalaryTransportPay;
    teacher.highSchoolAllowance = defaultSalaryHighSchoolAllowance;
    findTeacherData(teacherName, &teacher);
    const int oneOnTwoRate = teacher.oneOnTwoRate;
    const int oneOnOneRate = teacher.oneOnOneRate;
    const int transportPay = teacher.transportPay;
    const int highSchoolAllowance = teacher.highSchoolAllowance;
    const QDate monthStart(month.year(), month.month(), 1);
    const QDate monthEnd(month.year(), month.month(), month.daysInMonth());

    QMap<QDate, SalaryDaySummary> summaries;
    QDate day = monthStart;

    while (day <= monthEnd)
    {
        summaries.insert(day, SalaryDaySummary());
        day = day.addDays(1);
    }

    QDate weekMonday = mondayOf(monthStart);

    while (weekMonday <= monthEnd)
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
            if (QFile::exists(scheduleFilePath(weekMonday))) { printer->abort(); return; }
            weekMonday = weekMonday.addDays(7);
            continue;
        }

        QMap<QString, QVector<LessonRecord>> lessonSlots;

        for (const LessonRecord &entry :
             scheduleEntriesFor(loadedMonday, loadedSchedule, loadedDays, loadedPeriods))
        {
            if (entry.teacherName != teacherName ||
                entry.date < monthStart ||
                entry.date > monthEnd ||
                lessonDataIsIncomplete(entry.studentName, entry.subject))
            {
                continue;
            }

            const QString key = QString("%1|%2|%3")
                                    .arg(entry.date.toString("yyyyMMdd"))
                                    .arg(entry.teacherIndex)
                                    .arg(entry.periodIndex);
            lessonSlots[key].append(entry);
        }

        for (const QVector<LessonRecord> &slotEntries : lessonSlots)
        {
            if (slotEntries.isEmpty())
            {
                continue;
            }

            SalaryDaySummary &summary = summaries[slotEntries.first().date];

            if (slotEntries.size() >= 2)
            {
                ++summary.oneOnTwoCount;
            }
            else
            {
                ++summary.oneOnOneCount;
            }

            for (const LessonRecord &entry : slotEntries)
            {
                if (entry.studentGrade.contains("高"))
                {
                    ++summary.highSchoolAllowanceCount;
                }
            }
        }

        weekMonday = weekMonday.addDays(7);
    }

    int grandTotal = 0;
    QMap<QDate, TeacherDailyPayData> dailyPayByDate;

    for (const TeacherDailyPayData &dailyPay : dailyPays)
    {
        if (dailyPay.teacherName.trimmed() == teacherName.trimmed() &&
            dailyPay.date >= monthStart &&
            dailyPay.date <= monthEnd)
        {
            dailyPayByDate.insert(dailyPay.date, dailyPay);
        }
    }

    for (QMap<QDate, SalaryDaySummary>::iterator it = summaries.begin();
         it != summaries.end();
         ++it)
    {
        SalaryDaySummary &summary = it.value();

        if (dailyPayByDate.contains(it.key()))
        {
            const TeacherDailyPayData dailyPay = dailyPayByDate.value(it.key());
            summary.highSchoolAllowanceCount = dailyPay.highSchoolStudentCount;
            summary.businessPay = dailyPay.businessPay;
            summary.transportPay = dailyPay.transportPay;
        }
        else if (summary.oneOnTwoCount > 0 ||
                 summary.oneOnOneCount > 0 ||
                 summary.highSchoolAllowanceCount > 0)
        {
            summary.businessPay = 0;
            summary.transportPay = transportPay;
        }

        grandTotal += summary.total(
            oneOnTwoRate,
            oneOnOneRate,
            highSchoolAllowance);
    }

    auto drawBoxText = [&painter, this](
                           const QRectF &rect,
                           const QString &text,
                           int alignment,
                           bool bold = false)
    {
        painter.drawRect(rect);
        drawSchedulePrintText(
            &painter,
            rect.adjusted(3, 1, -3, -1),
            text,
            alignment,
            bold);
    };

    drawSchedulePrintText(
        &painter,
        QRectF(area.left(), area.top(), area.width() * 0.35, 42 * scale),
        QString("%1年 %2月分").arg(month.year()).arg(month.month()),
        Qt::AlignCenter,
        true);
    drawSchedulePrintText(
        &painter,
        QRectF(area.left() + area.width() * 0.35, area.top(), area.width() * 0.65, 42 * scale),
        "給与支払明細書",
        Qt::AlignCenter,
        true);

    const qreal infoTop = area.top() + 44 * scale;
    drawSchedulePrintText(
        &painter,
        QRectF(area.left(), infoTop, area.width() * 0.5, 24 * scale),
        QString("給与計算期間　%1　～　%2")
            .arg(monthStart.toString("yyyy年M月d日"))
            .arg(monthEnd.toString("yyyy年M月d日")),
        Qt::AlignLeft | Qt::AlignVCenter);
    drawSchedulePrintText(
        &painter,
        QRectF(area.left(), infoTop + 26 * scale, area.width() * 0.5, 24 * scale),
        "片倉町駅前教室",
        Qt::AlignLeft | Qt::AlignVCenter);
    drawSchedulePrintText(
        &painter,
        QRectF(area.left() + area.width() * 0.55, infoTop + 26 * scale, area.width() * 0.45, 24 * scale),
        QString("講師　%1").arg(teacherName),
        Qt::AlignLeft | Qt::AlignVCenter);

    const qreal tableTop = area.top() + 100 * scale;
    const qreal rowHeight = 20 * scale;
    const QVector<qreal> widths = {
        82 * scale,
        54 * scale,
        58 * scale,
        54 * scale,
        58 * scale,
        74 * scale,
        74 * scale,
        74 * scale,
        96 * scale};
    QStringList headers = {
        "勤務日",
        "1:2授業",
        "コマ給",
        "1:1授業",
        "コマ給",
        "高校生手当",
        "業務給",
        "交通費",
        "小計"};

    qreal x = area.left();

    for (int i = 0; i < headers.size(); ++i)
    {
        drawBoxText(
            QRectF(x, tableTop, widths[i], rowHeight),
            headers[i],
            Qt::AlignCenter,
            true);
        x += widths[i];
    }

    qreal y = tableTop + rowHeight;

    for (int dayIndex = 1; dayIndex <= month.daysInMonth(); ++dayIndex)
    {
        const QDate currentDay(month.year(), month.month(), dayIndex);
        const SalaryDaySummary summary = summaries.value(currentDay);
        const int subtotal = summary.total(
            oneOnTwoRate,
            oneOnOneRate,
            highSchoolAllowance);
        QStringList row = {
            currentDay.toString("M月d日"),
            summary.oneOnTwoCount > 0 ? QString::number(summary.oneOnTwoCount) : QString(),
            summary.oneOnTwoCount > 0 ? QString::number(oneOnTwoRate) : QString(),
            summary.oneOnOneCount > 0 ? QString::number(summary.oneOnOneCount) : QString(),
            summary.oneOnOneCount > 0 ? QString::number(oneOnOneRate) : QString(),
            summary.highSchoolAllowanceCount > 0
                ? QString::number(summary.highSchoolAllowanceCount * highSchoolAllowance)
                : QString(),
            summary.businessPay > 0 ? QString::number(summary.businessPay) : QString(),
            summary.transportPay > 0 ? QString::number(summary.transportPay) : QString(),
            subtotal > 0 ? moneyText(subtotal) : QString("-")};

        x = area.left();

        for (int i = 0; i < row.size(); ++i)
        {
            drawBoxText(
                QRectF(x, y, widths[i], rowHeight),
                row[i],
                i == 0 ? Qt::AlignCenter : Qt::AlignRight | Qt::AlignVCenter);
            x += widths[i];
        }

        y += rowHeight;
    }

    const QRectF totalLabel(area.left() + 420 * scale, y + 8 * scale, 100 * scale, 24 * scale);
    const QRectF totalBox(area.left() + 520 * scale, y + 8 * scale, 128 * scale, 24 * scale);
    drawSchedulePrintText(
        &painter,
        totalLabel,
        "支給額合計",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        totalBox,
        QString("￥ %1").arg(moneyText(grandTotal)),
        Qt::AlignRight | Qt::AlignVCenter,
        true);

    y += 56 * scale;
    drawSchedulePrintText(
        &painter,
        QRectF(area.left(), y, area.width(), 24 * scale),
        "控除",
        Qt::AlignLeft | Qt::AlignVCenter);

    QStringList deductionHeaders = {
        "住民税", "所得税", "厚生年金", "健康保険", "雇用保険"};
    x = area.left();
    int deductionTotal = 0;

    for (int i = 0; i < deductionHeaders.size(); ++i)
    {
        const int deduction =
            i < deductions.size() ? qMax(0, deductions[i]) : 0;
        deductionTotal += deduction;

        drawBoxText(QRectF(x, y + 26 * scale, 96 * scale, rowHeight), deductionHeaders[i], Qt::AlignCenter);
        drawBoxText(QRectF(x, y + 26 * scale + rowHeight, 96 * scale, rowHeight), moneyText(deduction), Qt::AlignCenter);
        x += 96 * scale;
    }

    const QRectF deductionTotalLabel(area.left() + 420 * scale, y + 58 * scale, 100 * scale, 24 * scale);
    const QRectF deductionTotalBox(area.left() + 520 * scale, y + 58 * scale, 128 * scale, 24 * scale);
    drawSchedulePrintText(
        &painter,
        deductionTotalLabel,
        "控除額合計",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        deductionTotalBox,
        deductionTotal > 0
            ? QString("￥ %1").arg(moneyText(deductionTotal))
            : QString("￥ -"),
        Qt::AlignRight | Qt::AlignVCenter,
        true);

    const QRectF payLabel(area.left() + 360 * scale, area.bottom() - 50 * scale, 120 * scale, 36 * scale);
    const QRectF payBox(area.left() + 490 * scale, area.bottom() - 58 * scale, 160 * scale, 46 * scale);
    drawSchedulePrintText(
        &painter,
        payLabel,
        "差引支給額",
        Qt::AlignRight | Qt::AlignVCenter);
    drawBoxText(
        payBox,
        QString("￥ %1").arg(moneyText(grandTotal - deductionTotal)),
        Qt::AlignRight | Qt::AlignVCenter,
        true);
}

// 1件分の指導報告書様式を印刷デバイスへ描画する
void MainWindow::renderGuidanceReportFormatForPrint(
    QPrinter *printer,
    const QString &grade,
    const QString &studentName,
    const QString &subjectName,
    const QStringList &materialNames)
{
    QPainter painter(printer);

    if (!painter.isActive())
    {
        return;
    }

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
        reportColor(guidanceReportTitleColor, Qt::black);
    const QColor infoTextColor =
        reportColor(guidanceReportInfoColor, Qt::black);
    const QColor boldTextColor =
        reportColor(guidanceReportBoldTextColor, Qt::black);
    const QColor normalTextColor =
        reportColor(guidanceReportTextColor, Qt::black);
    const QPen outerPen =
        reportPen(reportColor(guidanceReportOuterLineColor, Qt::black), guidanceReportOuterLineWidth);
    const QPen normalPen =
        reportPen(reportColor(guidanceReportLineColor, Qt::black), guidanceReportLineWidth);
    const QPen lightPen =
        reportPen(reportColor(guidanceReportGridLineColor, QColor(205, 205, 205)), guidanceReportGridLineWidth);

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
                : (bold ? guidanceReportBoldFontPointSize : guidanceReportTextFontPointSize);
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
                {materialNames.value(i), ""},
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
        guidanceReportTitleFontPointSize,
        titleTextColor);

    const QString reportGrade = reportFieldText(grade, 2);
    const QString reportStudentName =
        studentName.trimmed().isEmpty()
            ? reportBlankText(6)
            : studentNameWithHonorific(grade, studentName, true);
    const QString reportSubject = reportFieldText(subjectName, 2);

    drawText(
        QRectF(area.left(), area.top() + titleHeight, area.width(), infoHeight),
        QString("学年　%1　　　氏名　%2　　　教科　%3ㅤ")
            .arg(reportGrade)
            .arg(reportStudentName)
            .arg(reportSubject),
        Qt::AlignRight | Qt::AlignVCenter,
        true,
        guidanceReportInfoFontPointSize,
        infoTextColor);

    const qreal blockTop = area.top() + titleHeight + infoHeight + headerGap;
    const qreal blockHeight = (area.bottom() - blockTop - blockGap) / 2.0;

    drawInputBlock(QRectF(area.left(), blockTop, area.width(), blockHeight));
    drawInputBlock(QRectF(area.left(), blockTop + blockHeight + blockGap, area.width(), blockHeight));
}

#if 0
void MainWindow::renderGuidanceReportFormatForPrint(
    QPrinter *printer,
    const QString &grade,
    const QString &studentName,
    const QString &subjectName,
    const QString &materialName)
{
    QPainter painter(printer);

    if (!painter.isActive())
    {
        return;
    }

    const QRectF pageRect =
        printer->pageLayout().paintRectPixels(printer->resolution());
    const qreal scale = qMax(1.0, printer->resolution() / 96.0);
    const QRectF area = pageRect.adjusted(
        55 * scale,
        55 * scale,
        -55 * scale,
        -55 * scale);
    const qreal headerHeight = 78 * scale;
    const qreal gap = 22 * scale;
    const qreal reportTop = area.top() + headerHeight;
    const qreal reportHeight =
        (area.bottom() - reportTop - gap) / 2.0;

    auto drawReport = [this, &painter, scale, materialName](const QRectF &rect)
    {
        const QPen borderPen(Qt::black, 2);
        const QPen normalPen(Qt::black, 1);
        const QPen gridPen(QColor(220, 220, 220), 1);
        const qreal left = rect.left() + 14 * scale;
        const qreal right = rect.right() - 14 * scale;
        const qreal width = right - left;
        const qreal labelHeight = 18 * scale;
        const qreal rowHeight = 26 * scale;

        auto drawGrid = [&](const QRectF &box)
        {
            painter.save();
            painter.setPen(gridPen);

            const qreal cell = 12 * scale;

            for (qreal x = box.left() + cell; x < box.right(); x += cell)
            {
                painter.drawLine(QPointF(x, box.top()), QPointF(x, box.bottom()));
            }

            for (qreal y = box.top() + cell; y < box.bottom(); y += cell)
            {
                painter.drawLine(QPointF(box.left(), y), QPointF(box.right(), y));
            }

            painter.drawLine(
                QPointF(box.center().x(), box.top()),
                QPointF(box.center().x(), box.bottom()));
            painter.drawLine(
                QPointF(box.left(), box.center().y()),
                QPointF(box.right(), box.center().y()));
            painter.restore();
        };

        auto drawBox = [&](const QRectF &box, bool grid = true)
        {
            if (grid)
            {
                drawGrid(box);
            }

            painter.setPen(normalPen);
            painter.drawRect(box);
        };

        auto drawLabel = [&](const QRectF &box, const QString &text)
        {
            drawSchedulePrintText(
                &painter,
                box,
                text,
                Qt::AlignLeft | Qt::AlignVCenter,
                true);
        };

        painter.setPen(borderPen);
        painter.drawRect(rect);

        qreal y = rect.top() + 14 * scale;

#if 0
        drawSchedulePrintText(
            &painter,
            QRectF(rect.left(), rect.top() + 5 * scale, rect.width(), 24 * scale),
            "指導報告書",
            Qt::AlignCenter,
            true);

        const qreal subjectWidth = width * 0.34;
        const qreal gradeWidth = width * 0.18;
        const qreal nameWidth = width - subjectWidth - gradeWidth - 16 * scale;
        const QRectF subjectLabel(left, y, 40 * scale, rowHeight);
        const QRectF subjectBox(subjectLabel.right(), y, subjectWidth - 40 * scale, rowHeight);
        const QRectF gradeLabel(subjectBox.right() + 8 * scale, y, 40 * scale, rowHeight);
        const QRectF gradeBox(gradeLabel.right(), y, gradeWidth - 40 * scale, rowHeight);
        const QRectF nameLabel(gradeBox.right() + 8 * scale, y, 48 * scale, rowHeight);
        const QRectF nameBox(nameLabel.right(), y, nameWidth - 48 * scale, rowHeight);

        drawLabel(subjectLabel, "教科");
        drawBox(subjectBox);
        drawLabel(gradeLabel, "学年");
        drawBox(gradeBox);
        drawLabel(nameLabel, "氏名");
        drawBox(nameBox);
        y += rowHeight + 5 * scale;
#endif

        const QRectF dateLabel(left, y, 40 * scale, rowHeight);
        const QRectF dateBox(dateLabel.right(), y, 118 * scale, rowHeight);
        const QRectF timeLabel(dateBox.right() + 8 * scale, y, 40 * scale, rowHeight);
        const QRectF timeBox(timeLabel.right(), y, 150 * scale, rowHeight);
        const QRectF attendanceBox(timeBox.right() + 8 * scale, y, right - timeBox.right() - 8 * scale, rowHeight);

        drawLabel(dateLabel, "日付");
        drawBox(dateBox, false);
        painter.drawLine(dateBox.topLeft(), dateBox.bottomRight());
        drawLabel(timeLabel, "時刻");
        drawBox(timeBox, false);
        drawSchedulePrintText(
            &painter,
            timeBox.adjusted(8 * scale, 0, -8 * scale, 0),
            "   ：      ～      ：   ",
            Qt::AlignCenter);
        drawBox(attendanceBox, false);
        drawSchedulePrintText(
            &painter,
            attendanceBox.adjusted(8 * scale, 0, -8 * scale, 0),
            "出席・欠席        分",
            Qt::AlignLeft | Qt::AlignVCenter);
        y += rowHeight + 8 * scale;

        drawLabel(QRectF(left, y, width, labelHeight), "指導内容");
        y += labelHeight;

        const QRectF unitLabel(left, y, 58 * scale, rowHeight);
        const QRectF unitBox(unitLabel.right(), y, right - unitLabel.right(), rowHeight);
        drawSchedulePrintText(
            &painter,
            unitLabel,
            "単元名",
            Qt::AlignLeft | Qt::AlignVCenter);
        drawBox(unitBox);
        y += rowHeight;

        const qreal materialLabelWidth = 72 * scale;
        const qreal pageWidth = 92 * scale;
        const qreal problemWidth = 116 * scale;
        const qreal materialWidth = width - materialLabelWidth - pageWidth - problemWidth;

        for (int i = 0; i < 3; ++i)
        {
            const QRectF materialBox(left + materialLabelWidth, y, materialWidth, rowHeight);
            const QRectF pageBox(materialBox.right(), y, pageWidth, rowHeight);
            const QRectF problemBox(pageBox.right(), y, problemWidth, rowHeight);

            if (i == 0)
            {
                drawSchedulePrintText(
                    &painter,
                    QRectF(left, y, materialLabelWidth, rowHeight),
                    "教材名",
                    Qt::AlignLeft | Qt::AlignVCenter);
                drawSchedulePrintText(
                    &painter,
                    pageBox.adjusted(3 * scale, 0, -3 * scale, 0),
                    "ページ",
                    Qt::AlignCenter,
                    true);
                drawSchedulePrintText(
                    &painter,
                    problemBox.adjusted(3 * scale, 0, -3 * scale, 0),
                    "問題番号",
                    Qt::AlignCenter,
                    true);
            }

            drawBox(materialBox);
            drawBox(pageBox);
            drawBox(problemBox);

            if (i == 0 && !materialName.trimmed().isEmpty())
            {
                drawSchedulePrintText(
                    &painter,
                    materialBox.adjusted(5 * scale, 0, -5 * scale, 0),
                    materialName,
                    Qt::AlignLeft | Qt::AlignVCenter);
            }

            y += rowHeight;
        }

        y += 6 * scale;
        drawLabel(QRectF(left, y, width, labelHeight), "宿題実施状況");
        y += labelHeight;

        const qreal metricSlot = width / 4.0;
        const qreal smallLabel = 56 * scale;
        const qreal smallBox = 38 * scale;
        const QStringList homeworkLabels = {
            "宿題実施", "正答率", "小テスト", "理解度"};
        const QStringList homeworkSuffixes = {
            " / 10", " %", " / 10", " / 5"};
        qreal x = left;

        for (int i = 0; i < homeworkLabels.size(); ++i)
        {
            drawSchedulePrintText(
                &painter,
                QRectF(x, y, smallLabel, rowHeight),
                homeworkLabels[i],
                Qt::AlignLeft | Qt::AlignVCenter);
            const QRectF valueBox(x + smallLabel, y, smallBox, rowHeight);
            drawBox(valueBox, false);
            drawSchedulePrintText(
                &painter,
                QRectF(valueBox.right() + 2 * scale, y, 42 * scale, rowHeight),
                homeworkSuffixes[i],
                Qt::AlignLeft | Qt::AlignVCenter);
            x += metricSlot;
        }
        y += rowHeight + 6 * scale;

        const qreal memoBottom = rect.bottom() - 40 * scale;
        const QRectF memoLabel(left, y, 76 * scale, memoBottom - y);
        const QRectF memoBox(memoLabel.right(), y, right - memoLabel.right(), memoBottom - y);
        drawSchedulePrintText(
            &painter,
            memoLabel,
            "備考",
            Qt::AlignLeft | Qt::AlignTop);
        drawBox(memoBox);

        const QRectF nextLabel(left, rect.bottom() - 32 * scale, 76 * scale, 24 * scale);
        const QRectF nextBox(nextLabel.right(), nextLabel.top(), right - nextLabel.right(), 24 * scale);
        drawSchedulePrintText(
            &painter,
            nextLabel,
            "次回予定",
            Qt::AlignLeft | Qt::AlignVCenter,
            true);
        drawBox(nextBox);
    };

    drawSchedulePrintText(
        &painter,
        QRectF(area.left(), area.top(), area.width(), 30 * scale),
        "指導報告書",
        Qt::AlignCenter,
        true);

    const QRectF infoBox(
        area.left(),
        area.top() + 36 * scale,
        area.width(),
        30 * scale);
    const qreal infoWidth = infoBox.width() / 3.0;

    painter.setPen(QPen(Qt::black, 2));
    painter.drawRect(infoBox);
    painter.drawLine(
        QPointF(infoBox.left() + infoWidth, infoBox.top()),
        QPointF(infoBox.left() + infoWidth, infoBox.bottom()));
    painter.drawLine(
        QPointF(infoBox.left() + infoWidth * 2.0, infoBox.top()),
        QPointF(infoBox.left() + infoWidth * 2.0, infoBox.bottom()));

    drawSchedulePrintText(
        &painter,
        QRectF(infoBox.left(), infoBox.top(), infoWidth, infoBox.height()),
        QString("学年　%1").arg(grade),
        Qt::AlignCenter,
        true);
    drawSchedulePrintText(
        &painter,
        QRectF(infoBox.left() + infoWidth, infoBox.top(), infoWidth, infoBox.height()),
        QString("氏名　%1").arg(studentName),
        Qt::AlignCenter,
        true);
    drawSchedulePrintText(
        &painter,
        QRectF(infoBox.left() + infoWidth * 2.0, infoBox.top(), infoWidth, infoBox.height()),
        QString("教科　%1").arg(subjectName),
        Qt::AlignCenter,
        true);

    drawReport(QRectF(area.left(), reportTop, area.width(), reportHeight));
    drawReport(QRectF(area.left(), reportTop + reportHeight + gap, area.width(), reportHeight));
}
#endif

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
    const QFont previousFont = painter->font();
    QFont currentFont = previousFont;
    currentFont.setBold(bold);

    int pointSize =
        bold
            ? schedulePrintHeaderFontPointSize
            : schedulePrintFontPointSize;

    const bool autoShrinkText = schedulePrintAutoShrinkText != 0;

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
    painter->setPen(QPen(schedulePrintColor(scheduleTextColor)));
    painter->drawText(
        rect,
        alignment | Qt::TextWordWrap,
        text);
    painter->setPen(previousPen);
    painter->setFont(previousFont);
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

// Qtのプレビューから実際のPDFファイルへの保存が選ばれたときだけ、安全な保存処理を通す。
void MainWindow::execPrintPreview(QPrintPreviewDialog &preview, const std::function<void(QPrinter *)> &render)
{
    QString savedPath;
    const auto connection = connect(&preview, &QPrintPreviewDialog::paintRequested, this, [&](QPrinter *printer)
    {
        const QString path = printer->outputFileName();
        if (printer->outputFormat() != QPrinter::PdfFormat || path.isEmpty())
        {
            render(printer);
            return;
        }

        if (renderPdfToFile(printer, path, [&](QPrinter *target)
        {
            render(target);
            return true; // 描画結果は一時PDFとプリンターの状態から検証する。
        }))
            savedPath = path;
    });
    const int result = preview.exec();
    disconnect(connection);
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

// 破損週や未完成授業を無視して給与明細を作らない。
bool MainWindow::validateSalarySources(const QString &teacherName, const QDate &month) const
{
    const QDate first(month.year(), month.month(), 1);
    const QDate last(month.year(), month.month(), month.daysInMonth());
    if (!first.isValid()) return false;
    for (QDate week = mondayOf(first); week <= last; week = week.addDays(7))
    {
        QVector<QVector<TeacherColumn>> loaded;
        QDate loadedMonday;
        QStringList loadedDays = days;
        QStringList loadedPeriods = periods;
        if (week == scheduleMonday)
        {
            loaded = schedule;
            loadedMonday = scheduleMonday;
        }
        else if (!loadScheduleDataFromFile(week, &loadedMonday, &loaded, &loadedDays, &loadedPeriods))
        {
            if (!QFile::exists(scheduleFilePath(week))) continue;
            QMessageBox::warning(const_cast<MainWindow *>(this), "給与集計を中止しました",
                "読み込めない週があるため集計できません。\n" + scheduleFilePath(week));
            return false;
        }
        for (const LessonRecord &entry : scheduleEntriesFor(loadedMonday, loaded, loadedDays, loadedPeriods))
            if (entry.teacherName == teacherName && entry.date >= first && entry.date <= last &&
                lessonDataIsIncomplete(entry.studentName, entry.subject))
            {
                QMessageBox::warning(const_cast<MainWindow *>(this), "給与集計を中止しました",
                    entry.date.toString("yyyy-MM-dd") + " " + entry.period + " に生徒名・教科が未入力の授業があります。");
                return false;
            }
    }
    return true;
}
