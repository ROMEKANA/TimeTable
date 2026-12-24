#include "settingsdialog.h"
#include "salarySettings.h"
#include "scheduleCapacity.h"
#include "editidle.h"
#include "pdfoutputsettings.h"
#include "studentListPrint.h"
#include "studentSchedule.h"
#include "editpassword.h"
#include "ui_settingsdialog.h"

#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonValue>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>

namespace
{
    // JSON配列から空要素と重複を除いた文字列一覧を取得する
    QStringList stringListFromJson(const QJsonObject &root, const QString &key)
    {
        QStringList values;

        for (const QJsonValue &value : root.value(key).toArray())
        {
            const QString text = value.toString().trimmed();

            if (!text.isEmpty() && !values.contains(text))
            {
                values.append(text);
            }
        }

        return values;
    }

    // 文字列一覧をJSON配列へ変換する
    QJsonArray stringListToJson(const QStringList &values)
    {
        QJsonArray array;

        for (const QString &value : values)
        {
            array.append(value);
        }

        return array;
    }
}

// 現在の設定を読み込んで設定画面を構築する
SettingsDialog::SettingsDialog(
    const QJsonObject &settings,
    const QStringList &days,
    const QStringList &periods,
    bool scheduleStructureEditable,
    QWidget *parent)
    : QDialog(parent),
      ui(new Ui::SettingsDialog),
      sourceSettings(settings),
      resultSettings(settings),
      sourceDays(days),
      sourcePeriods(periods),
      resultDays(days),
      resultPeriods(periods)
{
    ui->setupUi(this);
    ui->scheduleStructureGroupBox->setEnabled(scheduleStructureEditable);
    ui->scheduleStructureNoticeLabel->setVisible(!scheduleStructureEditable);

    for (const int minutes : EditIdle::AllowedMinutes)
        ui->scheduleEditAutoLockMinutesComboBox->addItem(QString("%1分").arg(minutes), minutes);
    connect(ui->scheduleEditAutoLockCheckBox, &QCheckBox::toggled,
        ui->scheduleEditAutoLockMinutesComboBox, &QWidget::setEnabled);
    connect(ui->scheduleEditAutoLockCheckBox, &QCheckBox::toggled,
        ui->scheduleEditAutoLockMinutesLabel, &QWidget::setEnabled);

    setupStudentListPrintFields();
    loadSettings();
    setupColorButtons();
    // 表示時に色表記やフォント名が補正されても、利用者の変更として保存しない。
    collectSettings();
    initialFormSettings = resultSettings;
    resultSettings = sourceSettings;
    resultDays = sourceDays;
    resultPeriods = sourcePeriods;

    connect(ui->scheduleEditUnlockMethodComboBox, &QComboBox::currentIndexChanged,
        this, &SettingsDialog::selectUnlockMethod);
    connect(ui->scheduleEditPasswordButton, &QPushButton::clicked,
        this, &SettingsDialog::changeEditPassword);

    connect(ui->addSchoolButton, &QPushButton::clicked, this, &SettingsDialog::addSchoolRequested);
    connect(ui->schoolListWidget, &QListWidget::itemSelectionChanged, this, [this]()
    {
        ui->deleteSchoolButton->setEnabled(!ui->schoolListWidget->selectedItems().isEmpty());
    });
    connect(ui->deleteSchoolButton, &QPushButton::clicked, this, [this]()
    {
        const auto selected = ui->schoolListWidget->selectedItems();
        if (!selected.isEmpty()) emit deleteSchoolRequested(selected.first()->text());
    });

    connect(
        ui->buttonBox,
        &QDialogButtonBox::accepted,
        this,
        &SettingsDialog::acceptSettings);
    connect(
        ui->buttonBox,
        &QDialogButtonBox::rejected,
        this,
        &QDialog::reject);
    connect(
        ui->schedulePdfOutputDirButton,
        &QPushButton::clicked,
        this,
        [this]()
        {
            selectDirectory(
                ui->schedulePdfOutputDirLineEdit,
                "PDFの保存先フォルダーを選択");
        });
    connect(
        ui->guidanceReportPdfDirButton,
        &QPushButton::clicked,
        this,
        [this]()
        {
            selectDirectory(
                ui->guidanceReportPdfDirLineEdit,
                "分割前の指導報告書PDFフォルダを選択");
        });
    connect(
        ui->guidanceReportPdfOutputDirButton,
        &QPushButton::clicked,
        this,
        [this]()
        {
            selectDirectory(
                ui->guidanceReportPdfOutputDirLineEdit,
                "分割後の指導報告書PDF保存先を選択");
        });
}

// UIリソースを解放する
SettingsDialog::~SettingsDialog()
{
    delete ui;
}

// 保存操作で確定した設定を返す
QJsonObject SettingsDialog::settings() const
{
    return resultSettings;
}

// 保存操作で確定した曜日一覧を返す
QStringList SettingsDialog::days() const
{
    return resultDays;
}

// 保存操作で確定した時限一覧を返す
QStringList SettingsDialog::periods() const
{
    return resultPeriods;
}

// 最初に表示する設定タブを選ぶ
void SettingsDialog::setCurrentTab(int tabIndex)
{
    QWidget *const tabs[TabCount] = {
        ui->basicDataTab,
        ui->scheduleSettingsTab,
        ui->scheduleOutputTab,
        ui->guidanceReportTab,
        ui->teacherSettingsTab,
        ui->manualSettingsTab,
        ui->studentScheduleSettingsTab,
        ui->studentSettingsTab
    };
    ui->settingsTabWidget->setCurrentWidget(tabs[qBound(0, tabIndex, TabCount - 1)]);
}

// 学校ファイルの保存に成功した状態を一覧に表示する。
void SettingsDialog::setSchoolList(const QStringList &schools)
{
    ui->schoolListWidget->clear();
    ui->schoolListWidget->addItems(schools);
}

// 色選択ボタンと設定キーの対応を返す
QVector<SettingsDialog::ColorField> SettingsDialog::colorFields() const
{
    return {
        {ui->manualTextColorButton, "manualTextColor", "#202020"},
        {ui->manualHeadingColorButton, "manualHeadingColor", "#244765"},
        {ui->manualImportantColorButton, "manualImportantColor", "#c62828"},
        {ui->manualLinkColorButton, "manualLinkColor", "#1565c0"},
        {ui->manualBackgroundColorButton, "manualBackgroundColor", "#ffffff"},
        {ui->scheduleOddRowColorButton, "scheduleOddRowColor", "#f4f4f4"},
        {ui->scheduleEmptyCellColorButton, "scheduleEmptyCellColor", "#4a4a4a"},
        {ui->scheduleOddRowEmptyCellColorButton, "scheduleOddRowEmptyCellColor", "#3f3f3f"},
        {ui->scheduleOverCapacityCellColorButton, "scheduleOverCapacityCellColor", "#ff6b6b"},
        {ui->scheduleSelectedCellColorButton, "scheduleSelectedCellColor", "#1e3a8a"},
        {ui->scheduleSameStudentCellColorButton, "scheduleSameStudentCellColor", "#FFC0CB"},
        {ui->studentScheduleSurnameColorButton, "studentScheduleSurnameColor", "#FFC0CB"},
        {ui->scheduleSelectedCellTextColorButton, "scheduleSelectedCellTextColor", "#000000"},
        {ui->scheduleTextColorButton, "scheduleTextColor", "#000000"},
        {ui->scheduleOddRowTextColorButton, "scheduleOddRowTextColor", "#000000"},
        {ui->scheduleVerticalLineColorButton, "scheduleVerticalLineColor", "#7d7d7d"},
        {ui->scheduleHorizontalLineColorButton, "scheduleHorizontalLineColor", "#7d7d7d"},
        {ui->scheduleVerticalSectionLineColorButton, "scheduleVerticalSectionLineColor", "#373737"},
        {ui->scheduleHorizontalSectionLineColorButton, "scheduleHorizontalSectionLineColor", "#373737"},
        {ui->guidanceReportTitleColorButton, "guidanceReportTitleColor", "#000000"},
        {ui->guidanceReportInfoColorButton, "guidanceReportInfoColor", "#000000"},
        {ui->guidanceReportOuterLineColorButton, "guidanceReportOuterLineColor", "#000000"},
        {ui->guidanceReportLineColorButton, "guidanceReportLineColor", "#000000"},
        {ui->guidanceReportGridLineColorButton, "guidanceReportGridLineColor", "#cdcdcd"},
        {ui->guidanceReportBoldTextColorButton, "guidanceReportBoldTextColor", "#000000"},
        {ui->guidanceReportTextColorButton, "guidanceReportTextColor", "#000000"}};
}

// 月〜日の表示順と保存順を揃える。
QVector<QCheckBox *> SettingsDialog::dayCheckBoxes() const
{
    return {ui->day0CheckBox, ui->day1CheckBox, ui->day2CheckBox, ui->day3CheckBox,
            ui->day4CheckBox, ui->day5CheckBox, ui->day6CheckBox};
}

// 使用する曜日だけを固定の暦順で取り出す。
QStringList SettingsDialog::selectedDays() const
{
    QStringList values;
    for (const QCheckBox *box : dayCheckBoxes())
    {
        if (box->isChecked()) values.append(box->text());
    }
    return values;
}

// 保存値の補正と同じ入力範囲を使い、出力タブのグループ内にまとめる。
void SettingsDialog::setupStudentListPrintFields()
{
    auto *form = ui->studentListPrintFormLayout;
    for (const auto &field : StudentListPrint::integerFields)
    {
        auto *input = new QSpinBox(ui->studentListPrintGroupBox);
        input->setObjectName(QString::fromLatin1(field.key) + "SpinBox");
        input->setRange(field.minimum, field.maximum);
        input->setSuffix(field.suffix);
        form->addRow(field.label, input);
        studentListPrintInputs.append(input);
    }

    studentListPrintLineWidth = new QDoubleSpinBox(ui->studentListPrintGroupBox);
    studentListPrintLineWidth->setObjectName("studentListPrintLineWidthPtSpinBox");
    studentListPrintLineWidth->setDecimals(1);
    studentListPrintLineWidth->setSingleStep(0.1);
    studentListPrintLineWidth->setRange(StudentListPrint::minimumLineWidthPt, StudentListPrint::maximumLineWidthPt);
    studentListPrintLineWidth->setSuffix(" pt");
    form->insertRow(3, "罫線の太さ", studentListPrintLineWidth);
    setTabOrder(studentListPrintInputs.at(2), studentListPrintLineWidth);
    setTabOrder(studentListPrintLineWidth, studentListPrintInputs.at(3));

    auto *resetButton = new QPushButton("生徒一覧印刷を初期値に戻す", ui->studentListPrintGroupBox);
    resetButton->setObjectName("studentListPrintResetButton");
    resetButton->setAutoDefault(false);
    form->addRow(resetButton);
    connect(resetButton, &QPushButton::clicked, this, [this]()
    {
        studentListPrintResetRequested = true;
        setStudentListPrintFields({});
    });
}

void SettingsDialog::setStudentListPrintFields(const StudentListPrint::Settings &settings)
{
    qsizetype index = 0;
    for (const auto &field : StudentListPrint::integerFields)
        studentListPrintInputs.at(index++)->setValue(settings.*field.value);
    studentListPrintLineWidth->setValue(settings.lineWidthPt);
}

StudentListPrint::Settings SettingsDialog::studentListPrintFormSettings() const
{
    StudentListPrint::Settings settings;
    qsizetype index = 0;
    for (const auto &field : StudentListPrint::integerFields)
        settings.*field.value = studentListPrintInputs.at(index++)->value();
    settings.lineWidthPt = studentListPrintLineWidth->value();
    return settings;
}

// JSON設定を各入力欄へ読み込む
void SettingsDialog::loadSettings()
{
    setStudentListPrintFields(StudentListPrint::Settings::fromSettings(sourceSettings));

    for (QCheckBox *box : dayCheckBoxes())
    {
        box->setChecked(sourceDays.contains(box->text()));
    }
    ui->periodsPlainTextEdit->setPlainText(sourcePeriods.join('\n'));
    ui->gradesPlainTextEdit->setPlainText(stringListFromJson(sourceSettings, "grades").join('\n'));
    ui->gendersPlainTextEdit->setPlainText(stringListFromJson(sourceSettings, "genders").join('\n'));
    ui->subjectsPlainTextEdit->setPlainText(stringListFromJson(sourceSettings, "subjects").join('\n'));

    auto intValue = [this](const char *key, int defaultValue)
    {
        return sourceSettings.value(key).toInt(defaultValue);
    };
    auto textValue = [this](const char *key, const QString &defaultValue)
    {
        const QString text = sourceSettings.value(key).toString(defaultValue).trimmed();
        return text.isEmpty() ? defaultValue : text;
    };

    ui->manualFontFamilyComboBox->setCurrentFont(QFont(textValue("manualFontFamily", "Yu Gothic UI")));
    ui->manualBodyFontSizeSpinBox->setValue(intValue("manualBodyFontSize", 11));
    ui->manualTitleFontSizeSpinBox->setValue(intValue("manualTitleFontSize", 22));
    ui->manualHeadingFontSizeSpinBox->setValue(intValue("manualHeadingFontSize", 16));
    ui->manualSubheadingFontSizeSpinBox->setValue(intValue("manualSubheadingFontSize", 13));
    ui->manualLineHeightSpinBox->setValue(intValue("manualLineHeight", 140));
    ui->manualParagraphSpacingSpinBox->setValue(intValue("manualParagraphSpacing", 8));
    ui->manualMarginSpinBox->setValue(intValue("manualMargin", 16));

    auto *capacity = ui->maxStudentPerTeacherSpinBox;
    capacity->setRange(ScheduleCapacity::Minimum, ScheduleCapacity::Maximum);
    capacity->setToolTip(capacity->toolTip() + QString("\nデフォルト値: %1").arg(ScheduleCapacity::Default));
    capacity->setValue(intValue(ScheduleCapacity::Key, ScheduleCapacity::Default));
    ui->cellSectionSizeSpinBox->setValue(intValue("cellSectionSize", 115));
    ui->scheduleDisplayCellHeightSpinBox->setValue(intValue("scheduleDisplayCellHeight", 0));
    ui->scheduleDisplayFontPointSizeSpinBox->setValue(intValue("scheduleDisplayFontPointSize", 12));
    ui->scheduleDisplayHeaderFontPointSizeSpinBox->setValue(intValue("scheduleDisplayHeaderFontPointSize", 10));
    ui->scheduleDisplayHeaderHeightSpinBox->setValue(intValue("scheduleDisplayHeaderHeight", 44));
    ui->scheduleDisplayTimeHeaderWidthSpinBox->setValue(intValue("scheduleDisplayTimeHeaderWidth", 64));
    ui->scrollSpeedDoubleSpinBox->setValue(sourceSettings.value("scrollSpeed").toDouble(0.01));
    ui->scheduleVerticalLineWidthSpinBox->setValue(intValue("scheduleVerticalLineWidth", 1));
    ui->scheduleHorizontalLineWidthSpinBox->setValue(intValue("scheduleHorizontalLineWidth", 1));
    ui->scheduleVerticalSectionLineWidthSpinBox->setValue(intValue("scheduleVerticalSectionLineWidth", 2));
    ui->scheduleHorizontalSectionLineWidthSpinBox->setValue(intValue("scheduleHorizontalSectionLineWidth", 2));
    acceptedUnlockMethod = EditPassword::normalizeUnlockMethod(intValue("scheduleEditConfirmOnUnlock", EditPassword::Confirmation));
    pendingEditPassword = EditPassword::normalizeStoredValue(intValue("scheduleEditPassword", 0));
    ui->scheduleEditUnlockMethodComboBox->setCurrentIndex(acceptedUnlockMethod);
    ui->scheduleEditLockedOnStartupCheckBox->setChecked(intValue("scheduleEditLockedOnStartup", 1) != 0);
    const bool autoLockEnabled = EditIdle::enabled(sourceSettings);
    ui->scheduleEditAutoLockCheckBox->setChecked(autoLockEnabled);
    ui->scheduleEditAutoLockMinutesLabel->setEnabled(autoLockEnabled);
    ui->scheduleEditAutoLockMinutesComboBox->setEnabled(autoLockEnabled);
    ui->scheduleEditAutoLockMinutesComboBox->setCurrentIndex(
        ui->scheduleEditAutoLockMinutesComboBox->findData(EditIdle::minutes(sourceSettings)));
    ui->scheduleEditConfirmOnHistoryClearCheckBox->setChecked(intValue("scheduleEditConfirmOnHistoryClear", 1) != 0);

    ui->schedulePrintDarknessPercentSpinBox->setValue(intValue("schedulePrintDarknessPercent", 115));
    ui->schedulePrintLineWidthPercentSpinBox->setValue(intValue("schedulePrintLineWidthPercent", 100));
    ui->schedulePrintSizePercentSpinBox->setValue(intValue("schedulePrintSizePercent", 96));
    ui->schedulePrintFontPointSizeSpinBox->setValue(intValue("schedulePrintFontPointSize", 9));
    ui->schedulePrintHeaderFontPointSizeSpinBox->setValue(intValue("schedulePrintHeaderFontPointSize", 11));
    ui->schedulePrintTimeColumnPaddingSpinBox->setValue(intValue("schedulePrintTimeColumnPadding", 100));
    ui->schedulePrintDayHeaderHeightSpinBox->setValue(intValue("schedulePrintDayHeaderHeight", 100));
    ui->schedulePrintTeacherHeaderHeightSpinBox->setValue(intValue("schedulePrintTeacherHeaderHeight", 100));
    ui->schedulePrintAutoShrinkTextCheckBox->setChecked(intValue("schedulePrintAutoShrinkText", 0) != 0);
    ui->openAfterPdfExportCheckBox->setChecked(PdfOutputSettings::openAfterSave(
        sourceSettings, PdfOutputSettings::OpenAfterExport));
    ui->schedulePdfOutputDirLineEdit->setText(textValue("schedulePdfOutputDir", "schedulePDF"));

    const auto studentTemplate = StudentSchedule::TextTemplate::fromSettings(sourceSettings);
    ui->studentScheduleIntroductionLineEdit->setText(studentTemplate.introduction);
    ui->studentScheduleTemplatePlainTextEdit->setPlainText(studentTemplate.student);
    ui->studentScheduleClosingLineEdit->setText(studentTemplate.closing);
    ui->studentHonorificEnabledCheckBox->setChecked(intValue("studentHonorificEnabled", 1) != 0);
    ui->studentHonorificDefaultSuffixLineEdit->setText(textValue("studentHonorificDefaultSuffix", "さん"));
    ui->studentHonorificSpecialGenderLineEdit->setText(textValue("studentHonorificSpecialGender", "男性"));
    ui->studentHonorificSpecialSuffixLineEdit->setText(textValue("studentHonorificSpecialSuffix", "くん"));
    ui->teacherScheduleBlocksPerPageSpinBox->setValue(intValue("teacherScheduleBlocksPerPage", 5));
    ui->teacherScheduleOneLessonPerLineCheckBox->setChecked(intValue("teacherScheduleOneLessonPerLine", 1) != 0);
    ui->teacherScheduleFontPointSizeSpinBox->setValue(intValue("teacherScheduleFontPointSize", 9));
    ui->teacherScheduleIncludeEmptyStudentSlotsCheckBox->setChecked(intValue("teacherScheduleIncludeEmptyStudentSlots", 1) != 0);
    ui->teacherScheduleIncludeEmptySlotsCheckBox->setChecked(intValue("teacherScheduleIncludeEmptySlots", 0) != 0);
    ui->studentSelectionVisibleRowCountSpinBox->setValue(intValue("studentSelectionVisibleRowCount", 10));

    ui->guidanceReportTitleFontPointSizeSpinBox->setValue(intValue("guidanceReportTitleFontPointSize", 15));
    ui->guidanceReportInfoFontPointSizeSpinBox->setValue(intValue("guidanceReportInfoFontPointSize", 18));
    ui->guidanceReportOuterLineWidthSpinBox->setValue(intValue("guidanceReportOuterLineWidth", 3));
    ui->guidanceReportLineWidthSpinBox->setValue(intValue("guidanceReportLineWidth", 1));
    ui->guidanceReportGridLineWidthSpinBox->setValue(intValue("guidanceReportGridLineWidth", 1));
    ui->guidanceReportBoldFontPointSizeSpinBox->setValue(intValue("guidanceReportBoldFontPointSize", 9));
    ui->guidanceReportTextFontPointSizeSpinBox->setValue(intValue("guidanceReportTextFontPointSize", 9));
    ui->openAfterGuidancePdfSplitCheckBox->setChecked(PdfOutputSettings::openAfterSave(
        sourceSettings, PdfOutputSettings::OpenAfterSplit));
    ui->skipGuidanceReportPdfDiscardConfirmationCheckBox->setChecked(
        sourceSettings.value(PdfOutputSettings::SkipGuidanceReportDiscardConfirmation).toBool(false));
    ui->guidanceReportPdfDirLineEdit->setText(textValue("guidanceReportPdfDir", "C:/SCAN"));
    ui->guidanceReportPdfOutputDirLineEdit->setText(textValue("guidanceReportPdfOutputDir", "C:/SCAN/分割後"));
    ui->guidanceReportPdfRemoveSpacesFromAutoInputCheckBox->setChecked(intValue("guidanceReportPdfRemoveSpacesFromAutoInput", 1) != 0);

    const auto salary = SalarySettings::fromSettings(sourceSettings);
    const auto loadSalaryField = [](QSpinBox *field, int value, int defaultValue)
    {
        field->setRange(0, TeacherPay::Maximum);
        field->setToolTip(field->toolTip() + QString("\nデフォルト値: %1円").arg(defaultValue));
        field->setValue(value);
    };
    loadSalaryField(ui->salaryOneOnTwoRateSpinBox, salary.oneOnTwo, SalarySettings::Defaults.oneOnTwo);
    loadSalaryField(ui->salaryOneOnOneRateSpinBox, salary.oneOnOne, SalarySettings::Defaults.oneOnOne);
    loadSalaryField(ui->salaryHighSchoolAllowanceSpinBox, salary.highSchool, SalarySettings::Defaults.highSchool);
    loadSalaryField(ui->salaryTransportPaySpinBox, salary.transport, SalarySettings::Defaults.transport);
}

// パスワード方式を有効にするには設定を、解除するには照合を済ませる。
void SettingsDialog::selectUnlockMethod(int method)
{
    const QSignalBlocker blocker(ui->scheduleEditUnlockMethodComboBox);
    ui->scheduleEditUnlockMethodComboBox->setCurrentIndex(acceptedUnlockMethod);

    if (method == EditPassword::Password && pendingEditPassword == 0)
    {
        changeEditPassword();
        if (pendingEditPassword == 0)
            return;
    }
    else if (acceptedUnlockMethod == EditPassword::Password &&
        !EditPassword::authenticate(this, pendingEditPassword))
    {
        return;
    }

    acceptedUnlockMethod = method;
    ui->scheduleEditUnlockMethodComboBox->setCurrentIndex(acceptedUnlockMethod);
}

// パスワード設定だけが終わっても、設定画面の保存までは変更を確定しない。
void SettingsDialog::changeEditPassword()
{
    const int changedPassword = EditPassword::change(this, pendingEditPassword);
    if (changedPassword != 0)
        pendingEditPassword = changedPassword;
}

// 各入力欄の内容を返却用設定へまとめる
void SettingsDialog::collectSettings()
{
    resultSettings = sourceSettings;
    resultDays = selectedDays();
    resultPeriods = listValues(ui->periodsPlainTextEdit);
    resultSettings["grades"] = stringListToJson(listValues(ui->gradesPlainTextEdit));
    resultSettings["genders"] = stringListToJson(listValues(ui->gendersPlainTextEdit));
    resultSettings["subjects"] = stringListToJson(listValues(ui->subjectsPlainTextEdit));

    resultSettings["manualFontFamily"] = ui->manualFontFamilyComboBox->currentFont().family();
    resultSettings["manualBodyFontSize"] = ui->manualBodyFontSizeSpinBox->value();
    resultSettings["manualTitleFontSize"] = ui->manualTitleFontSizeSpinBox->value();
    resultSettings["manualHeadingFontSize"] = ui->manualHeadingFontSizeSpinBox->value();
    resultSettings["manualSubheadingFontSize"] = ui->manualSubheadingFontSizeSpinBox->value();
    resultSettings["manualLineHeight"] = ui->manualLineHeightSpinBox->value();
    resultSettings["manualParagraphSpacing"] = ui->manualParagraphSpacingSpinBox->value();
    resultSettings["manualMargin"] = ui->manualMarginSpinBox->value();

    resultSettings[ScheduleCapacity::Key] = ui->maxStudentPerTeacherSpinBox->value();
    resultSettings["cellSectionSize"] = ui->cellSectionSizeSpinBox->value();
    resultSettings["scheduleDisplayCellHeight"] = ui->scheduleDisplayCellHeightSpinBox->value();
    resultSettings["scheduleDisplayFontPointSize"] = ui->scheduleDisplayFontPointSizeSpinBox->value();
    resultSettings["scheduleDisplayHeaderFontPointSize"] = ui->scheduleDisplayHeaderFontPointSizeSpinBox->value();
    resultSettings["scheduleDisplayHeaderHeight"] = ui->scheduleDisplayHeaderHeightSpinBox->value();
    resultSettings["scheduleDisplayTimeHeaderWidth"] = ui->scheduleDisplayTimeHeaderWidthSpinBox->value();
    resultSettings["scrollSpeed"] = ui->scrollSpeedDoubleSpinBox->value();
    resultSettings["scheduleVerticalLineWidth"] = ui->scheduleVerticalLineWidthSpinBox->value();
    resultSettings["scheduleHorizontalLineWidth"] = ui->scheduleHorizontalLineWidthSpinBox->value();
    resultSettings["scheduleVerticalSectionLineWidth"] = ui->scheduleVerticalSectionLineWidthSpinBox->value();
    resultSettings["scheduleHorizontalSectionLineWidth"] = ui->scheduleHorizontalSectionLineWidthSpinBox->value();
    resultSettings["scheduleEditConfirmOnUnlock"] = acceptedUnlockMethod;
    resultSettings["scheduleEditPassword"] = pendingEditPassword;
    resultSettings["scheduleEditLockedOnStartup"] = ui->scheduleEditLockedOnStartupCheckBox->isChecked() ? 1 : 0;
    resultSettings[EditIdle::EnabledKey] = ui->scheduleEditAutoLockCheckBox->isChecked();
    resultSettings[EditIdle::MinutesKey] = ui->scheduleEditAutoLockMinutesComboBox->currentData().toInt();
    resultSettings["scheduleEditConfirmOnHistoryClear"] = ui->scheduleEditConfirmOnHistoryClearCheckBox->isChecked() ? 1 : 0;

    resultSettings["schedulePrintDarknessPercent"] = ui->schedulePrintDarknessPercentSpinBox->value();
    resultSettings["schedulePrintLineWidthPercent"] = ui->schedulePrintLineWidthPercentSpinBox->value();
    resultSettings["schedulePrintSizePercent"] = ui->schedulePrintSizePercentSpinBox->value();
    resultSettings["schedulePrintFontPointSize"] = ui->schedulePrintFontPointSizeSpinBox->value();
    resultSettings["schedulePrintHeaderFontPointSize"] = ui->schedulePrintHeaderFontPointSizeSpinBox->value();
    resultSettings["schedulePrintTimeColumnPadding"] = ui->schedulePrintTimeColumnPaddingSpinBox->value();
    resultSettings["schedulePrintDayHeaderHeight"] = ui->schedulePrintDayHeaderHeightSpinBox->value();
    resultSettings["schedulePrintTeacherHeaderHeight"] = ui->schedulePrintTeacherHeaderHeightSpinBox->value();
    resultSettings["schedulePrintAutoShrinkText"] = ui->schedulePrintAutoShrinkTextCheckBox->isChecked() ? 1 : 0;
    resultSettings[PdfOutputSettings::OpenAfterExport] = ui->openAfterPdfExportCheckBox->isChecked();
    resultSettings["schedulePdfOutputDir"] = ui->schedulePdfOutputDirLineEdit->text().trimmed();

    const StudentSchedule::TextTemplate studentTemplate{
        ui->studentScheduleIntroductionLineEdit->text(),
        ui->studentScheduleTemplatePlainTextEdit->toPlainText(),
        ui->studentScheduleClosingLineEdit->text()};
    studentTemplate.writeSettings(resultSettings);
    resultSettings["studentHonorificEnabled"] = ui->studentHonorificEnabledCheckBox->isChecked() ? 1 : 0;
    resultSettings["studentHonorificDefaultSuffix"] = ui->studentHonorificDefaultSuffixLineEdit->text().trimmed();
    resultSettings["studentHonorificSpecialGender"] = ui->studentHonorificSpecialGenderLineEdit->text().trimmed();
    resultSettings["studentHonorificSpecialSuffix"] = ui->studentHonorificSpecialSuffixLineEdit->text().trimmed();
    resultSettings["teacherScheduleBlocksPerPage"] = ui->teacherScheduleBlocksPerPageSpinBox->value();
    resultSettings["teacherScheduleOneLessonPerLine"] = ui->teacherScheduleOneLessonPerLineCheckBox->isChecked() ? 1 : 0;
    resultSettings["teacherScheduleFontPointSize"] = ui->teacherScheduleFontPointSizeSpinBox->value();
    resultSettings["teacherScheduleIncludeEmptyStudentSlots"] = ui->teacherScheduleIncludeEmptyStudentSlotsCheckBox->isChecked() ? 1 : 0;
    resultSettings["teacherScheduleIncludeEmptySlots"] = ui->teacherScheduleIncludeEmptySlotsCheckBox->isChecked() ? 1 : 0;
    resultSettings["studentSelectionVisibleRowCount"] = ui->studentSelectionVisibleRowCountSpinBox->value();

    resultSettings["guidanceReportTitleFontPointSize"] = ui->guidanceReportTitleFontPointSizeSpinBox->value();
    resultSettings["guidanceReportInfoFontPointSize"] = ui->guidanceReportInfoFontPointSizeSpinBox->value();
    resultSettings["guidanceReportOuterLineWidth"] = ui->guidanceReportOuterLineWidthSpinBox->value();
    resultSettings["guidanceReportLineWidth"] = ui->guidanceReportLineWidthSpinBox->value();
    resultSettings["guidanceReportGridLineWidth"] = ui->guidanceReportGridLineWidthSpinBox->value();
    resultSettings["guidanceReportBoldFontPointSize"] = ui->guidanceReportBoldFontPointSizeSpinBox->value();
    resultSettings["guidanceReportTextFontPointSize"] = ui->guidanceReportTextFontPointSizeSpinBox->value();
    resultSettings[PdfOutputSettings::OpenAfterSplit] = ui->openAfterGuidancePdfSplitCheckBox->isChecked();
    resultSettings[PdfOutputSettings::SkipGuidanceReportDiscardConfirmation] =
        ui->skipGuidanceReportPdfDiscardConfirmationCheckBox->isChecked();
    resultSettings["guidanceReportPdfDir"] = ui->guidanceReportPdfDirLineEdit->text().trimmed();
    resultSettings["guidanceReportPdfOutputDir"] = ui->guidanceReportPdfOutputDirLineEdit->text().trimmed();
    resultSettings["guidanceReportPdfRemoveSpacesFromAutoInput"] = ui->guidanceReportPdfRemoveSpacesFromAutoInputCheckBox->isChecked() ? 1 : 0;

    SalarySettings::writeSettings(resultSettings, {ui->salaryOneOnTwoRateSpinBox->value(),
        ui->salaryOneOnOneRateSpinBox->value(), ui->salaryHighSchoolAllowanceSpinBox->value(),
        ui->salaryTransportPaySpinBox->value()});

    for (const ColorField &field : colorFields())
    {
        const QColor color(field.button->property("colorText").toString());
        resultSettings[field.key] =
            color.isValid() ? color.name() : QString(field.defaultColor);
    }
}

// 入力内容を検証して設定を確定する
void SettingsDialog::acceptSettings()
{
    struct RequiredList
    {
        QPlainTextEdit *editor;
        QString label;
    };

    if (selectedDays().isEmpty())
    {
        ui->settingsTabWidget->setCurrentIndex(BasicDataTab);
        ui->day0CheckBox->setFocus();
        QMessageBox::warning(this, "設定を保存できません", "曜日を1つ以上選択してください。");
        return;
    }

    const QVector<RequiredList> requiredLists = {
        {ui->periodsPlainTextEdit, "時限"},
        {ui->gradesPlainTextEdit, "学年"},
        {ui->gendersPlainTextEdit, "性別"},
        {ui->subjectsPlainTextEdit, "教科"}};

    for (const RequiredList &required : requiredLists)
    {
        if (!listValues(required.editor).isEmpty())
        {
            continue;
        }

        ui->settingsTabWidget->setCurrentIndex(BasicDataTab);
        required.editor->setFocus();
        QMessageBox::warning(
            this,
            "設定を保存できません",
            required.label + "を1件以上入力してください。");
        return;
    }

    const auto printSettings = studentListPrintFormSettings();
    const QString printError = printSettings.validationError();
    if (!printError.isEmpty())
    {
        setCurrentTab(ScheduleOutputTab);
        ui->scheduleOutputScrollArea->ensureWidgetVisible(ui->studentListPrintGroupBox);
        QMessageBox::warning(this, "生徒一覧印刷の設定を保存できません", printError);
        return;
    }

    collectSettings();
    QJsonObject changedSettings = sourceSettings;
    for (auto it = resultSettings.constBegin(); it != resultSettings.constEnd(); ++it)
        if (it.value() != initialFormSettings.value(it.key())) changedSettings[it.key()] = it.value();

    // 列幅・余白・人数などは組み合わせで検証するため、変更時も一括で保存する。
    const QJsonObject printFields = printSettings.toSettings();
    if (studentListPrintResetRequested || printFields != StudentListPrint::Settings::fromSettings(sourceSettings).toSettings())
        for (auto it = printFields.constBegin(); it != printFields.constEnd(); ++it)
            changedSettings[it.key()] = it.value();

    resultSettings = changedSettings;
    QDialog::accept();
}

// 色選択ボタンの表示と操作を設定する
void SettingsDialog::setupColorButtons()
{
    for (const ColorField &field : colorFields())
    {
        const QColor configuredColor(
            sourceSettings.value(field.key).toString(field.defaultColor));
        const QColor initialColor =
            configuredColor.isValid() ? configuredColor : QColor(field.defaultColor);
        updateColorButton(field.button, initialColor);

        connect(
            field.button,
            &QPushButton::clicked,
            this,
            [this, field]()
            {
                const QColor current(field.button->property("colorText").toString());
                const QColor selected = QColorDialog::getColor(
                    current.isValid() ? current : QColor(field.defaultColor),
                    this,
                    "色を選択");

                if (selected.isValid())
                {
                    updateColorButton(field.button, selected);
                }
            });
    }
}

// 色選択ボタンへ現在色を反映する
void SettingsDialog::updateColorButton(QPushButton *button, const QColor &color)
{
    const QString colorText = color.name();
    button->setText(colorText);
    button->setProperty("colorText", colorText);
    button->setStyleSheet(
        QString("background-color: %1; color: %2;")
            .arg(colorText)
            .arg(color.lightness() < 128 ? "#ffffff" : "#000000"));
}

// 対象のフォルダ入力欄を選択ダイアログで更新する
void SettingsDialog::selectDirectory(QLineEdit *lineEdit, const QString &title)
{
    const QString currentPath = lineEdit->text().trimmed();
    const QString selectedPath = QFileDialog::getExistingDirectory(
        this,
        title,
        QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(currentPath));

    if (!selectedPath.isEmpty())
    {
        lineEdit->setText(QDir::fromNativeSeparators(selectedPath));
    }
}

// 複数行入力を空要素と重複のない一覧へ変換する
QStringList SettingsDialog::listValues(const QPlainTextEdit *editor) const
{
    QStringList values;

    for (const QString &line : editor->toPlainText().split('\n'))
    {
        const QString text = line.trimmed();

        if (!text.isEmpty() && !values.contains(text))
        {
            values.append(text);
        }
    }

    return values;
}
