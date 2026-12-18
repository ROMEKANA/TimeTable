#include "mainwindow.h"
#include "pdfoutputsettings.h"
#include "salaryStatementPrint.h"
#include "ui_mainwindow.h"

#include <QComboBox>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QVBoxLayout>

namespace
{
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
}

// マスター既定値を使い、登録済み講師の個別単価があれば優先する。
TeacherPay::Rates MainWindow::salaryRatesFor(const QString &teacherName) const
{
    TeacherData teacher;
    teacher.name = teacherName;
    teacher.oneOnTwoRate = salaryDefaults.oneOnTwo;
    teacher.oneOnOneRate = salaryDefaults.oneOnOne;
    teacher.transportPay = salaryDefaults.transport;
    teacher.highSchoolAllowance = salaryDefaults.highSchool;
    findTeacherData(teacherName, &teacher);
    return {teacher.oneOnTwoRate, teacher.oneOnOneRate, teacher.highSchoolAllowance, teacher.transportPay};
}

// 表示中の週は編集中の内容を使い、他の週は既存ファイルを読み込む。
std::optional<SalaryCalculation::Days> MainWindow::salaryDaySummaries(const QString &teacherName, const QDate &month) const
{
    const QDate monthStart(month.year(), month.month(), 1);
    const QDate monthEnd(month.year(), month.month(), month.daysInMonth());
    if (!monthStart.isValid()) return std::nullopt;

    QVector<QVector<LessonRecord>> weeks;
    for (QDate week = mondayOf(monthStart); week <= monthEnd; week = week.addDays(7))
    {
        if (week == scheduleMonday)
        {
            weeks.append(scheduleEntries());
            continue;
        }

        QVector<QVector<TeacherColumn>> loadedSchedule;
        QDate loadedMonday;
        QStringList loadedDays;
        QStringList loadedPeriods;
        if (!loadScheduleDataFromFile(week, &loadedMonday, &loadedSchedule, &loadedDays, &loadedPeriods))
        {
            if (QFile::exists(scheduleFilePath(week))) return std::nullopt;
            continue;
        }
        weeks.append(scheduleEntriesFor(loadedMonday, loadedSchedule, loadedDays, loadedPeriods));
    }
    return SalaryCalculation::summarizeMonth(month, teacherName, weeks);
}

// 日別支給設定は、帳票に使う集計と同じコマ数から初期値を作る。
QVector<TeacherDailyPayData> MainWindow::salaryDailyPayDefaults(const QString &teacherName, const QDate &month) const
{
    const auto rates = salaryRatesFor(teacherName);
    const auto days = salaryDaySummaries(teacherName, month);
    return days ? SalaryCalculation::dailyDefaults(*days, teacherName, rates.transport) : QVector<TeacherDailyPayData>{};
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
        businessPayInput->setRange(0, TeacherPay::Maximum);
        businessPayInput->setSuffix(" 円");
        businessPayInput->setValue(dailyPay.businessPay);
        table.setCellWidget(row, 3, businessPayInput);

        auto *transportPayInput = new QSpinBox(&table);
        transportPayInput->setRange(0, TeacherPay::Maximum);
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
        spinBox->setRange(0, TeacherPay::Maximum);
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

    const auto rates = salaryRatesFor(teacherName);
    const auto days = salaryDaySummaries(teacherName, month);
    if (!days) { printer->abort(); return; }
    const auto statement = SalaryCalculation::makeStatement(*days, rates, teacherName, dailyPays, deductions);
    SalaryStatementPrint::render(printer, painter, teacherName, month, rates, statement,
        {schedulePrintFontPointSize, schedulePrintHeaderFontPointSize, schedulePrintAutoShrinkText != 0,
         schedulePrintColor(scheduleTextColor)});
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
