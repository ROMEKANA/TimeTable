#ifndef SETTINGSDIALOG_H
#define SETTINGSDIALOG_H

#include <QDialog>
#include <QJsonObject>
#include <QStringList>
#include <QVector>

namespace StudentListPrint { struct Settings; }

class QPushButton;
class QCheckBox;
class QColor;
class QDoubleSpinBox;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;

namespace Ui
{
class SettingsDialog;
}

class SettingsDialog : public QDialog
{
    Q_OBJECT

public:
    // 番号は既存のマニュアルリンクが参照するため、画面上の順序とは独立させる。
    enum TabIndex
    {
        BasicDataTab = 0,
        ScheduleTab = 1,
        ScheduleOutputTab = 2,
        GuidanceReportTab = 3,
        TeacherTab = 4,
        ManualTab = 5,
        StudentScheduleTab = 6,
        StudentTab = 7,
        TabCount
    };

    explicit SettingsDialog(const QJsonObject &settings, const QStringList &days, const QStringList &periods, bool scheduleStructureEditable, QWidget *parent = nullptr); // 現在の設定を読み込んで設定画面を構築する
    ~SettingsDialog() override; // UIリソースを解放する
    QJsonObject settings() const; // 保存操作で確定した設定を返す
    QStringList days() const; // 保存操作で確定した曜日一覧を返す
    QStringList periods() const; // 保存操作で確定した時限一覧を返す
    void setCurrentTab(int tabIndex); // 最初に表示する設定タブを選ぶ
    void setSchoolList(const QStringList &schools); // 保存済みの学校候補を表示する

signals:
    void addSchoolRequested();
    void deleteSchoolRequested(const QString &school);

private:
    struct ColorField
    {
        QPushButton *button;
        const char *key;
        const char *defaultColor;
    };

    Ui::SettingsDialog *ui;
    QJsonObject sourceSettings;
    QJsonObject initialFormSettings;
    QJsonObject resultSettings;
    QStringList sourceDays;
    QStringList sourcePeriods;
    QStringList resultDays;
    QStringList resultPeriods;
    int pendingEditPassword = 0;
    int acceptedUnlockMethod = 1;
    QVector<QSpinBox *> studentListPrintInputs;
    QDoubleSpinBox *studentListPrintLineWidth = nullptr;
    bool studentListPrintResetRequested = false;

    QVector<ColorField> colorFields() const; // 色選択ボタンと設定キーの対応を返す
    QVector<QCheckBox *> dayCheckBoxes() const; // 月〜日のチェックボックスを順に返す
    QStringList selectedDays() const; // チェックされた曜日を月〜日順に返す
    void setupStudentListPrintFields(); // 生徒一覧印刷の入力欄を作る
    void setStudentListPrintFields(const StudentListPrint::Settings &settings); // 生徒一覧印刷の入力欄へ値を反映する
    StudentListPrint::Settings studentListPrintFormSettings() const; // 生徒一覧印刷の入力値を取得する
    void loadSettings(); // JSON設定を各入力欄へ読み込む
    void selectUnlockMethod(int method); // 切り替え方式の変更に必要な設定・認証を行う
    void changeEditPassword(); // 親の設定画面を保存するまで新しいパスワードを仮保持する
    void collectSettings(); // 各入力欄の内容を返却用設定へまとめる
    void acceptSettings(); // 入力内容を検証して設定を確定する
    void setupColorButtons(); // 色選択ボタンの表示と操作を設定する
    void updateColorButton(QPushButton *button, const QColor &color); // 色選択ボタンへ現在色を反映する
    void selectDirectory(QLineEdit *lineEdit, const QString &title); // 対象のフォルダ入力欄を選択ダイアログで更新する
    QStringList listValues(const QPlainTextEdit *editor) const; // 複数行入力を空要素と重複のない一覧へ変換する
};

#endif // SETTINGSDIALOG_H
