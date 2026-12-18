#include "mainwindow.h"
#include "scheduleWeekJson.h"
#include "editpassword.h"
#include "ui_mainwindow.h"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QModelIndex>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPointF>
#include <QPushButton>
#include <QRect>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>

namespace
{
    constexpr int OverCapacityRole = Qt::UserRole + 1;

    // 指定インデックスがリストに含まれるか確認する
    bool containsIndex(const QVariantList &indexes, int index)
    {
        for (const QVariant &value : indexes)
        {
            if (value.toInt() == index)
            {
                return true;
            }
        }

        return false;
    }

    // 指定行が1コマの最後の生徒行か確認する
    bool isPeriodEndRow(const QObject *table, int row)
    {
        const int maxStudents =
            table->property("maxStudentPerTeacher").toInt();

        return maxStudents > 0 && (row + 1) % maxStudents == 0;
    }

    // 指定列が1日の最後の講師列か確認する
    bool isDayEndColumn(const QObject *table, int column)
    {
        return containsIndex(
            table->property("dayEndColumns").toList(),
            column);
    }

    // テーブルの動的プロパティから色を取得し、無効なら既定色を返す
    QColor scheduleColorProperty(
        const QObject *table,
        const char *name,
        const QColor &defaultColor)
    {
        const QColor color(table->property(name).toString());
        return color.isValid() ? color : defaultColor;
    }

    // テーブルの動的プロパティから線幅を取得し、無効なら既定値を返す
    int scheduleWidthProperty(
        const QObject *table,
        const char *name,
        int defaultWidth)
    {
        const QVariant value = table->property(name);

        if (!value.isValid() || !value.canConvert<int>())
        {
            return defaultWidth;
        }

        return qMax(0, value.toInt());
    }

    // 指定された色と太さで罫線を1本描く
    void drawScheduleLine(
        QPainter *painter,
        const QColor &color,
        int width,
        const QPointF &from,
        const QPointF &to)
    {
        if (width <= 0)
        {
            return;
        }

        painter->setPen(QPen(color, width));
        painter->drawLine(from, to);
    }

    // セルまたはヘッダーの通常線と区切り線を描く
    void drawScheduleLines(
        const QObject *table,
        QPainter *painter,
        const QRect &rect,
        bool drawRightThick,
        bool drawBottomThick)
    {
        painter->save();

        const QColor verticalLineColor = scheduleColorProperty(
            table,
            "scheduleVerticalLineColor",
            QColor(125, 125, 125));
        const QColor horizontalLineColor = scheduleColorProperty(
            table,
            "scheduleHorizontalLineColor",
            QColor(125, 125, 125));
        const QColor verticalSectionLineColor = scheduleColorProperty(
            table,
            "scheduleVerticalSectionLineColor",
            QColor(55, 55, 55));
        const QColor horizontalSectionLineColor = scheduleColorProperty(
            table,
            "scheduleHorizontalSectionLineColor",
            QColor(55, 55, 55));
        const int verticalLineWidth = scheduleWidthProperty(
            table,
            "scheduleVerticalLineWidth",
            1);
        const int horizontalLineWidth = scheduleWidthProperty(
            table,
            "scheduleHorizontalLineWidth",
            1);
        const int verticalSectionLineWidth = scheduleWidthProperty(
            table,
            "scheduleVerticalSectionLineWidth",
            3);
        const int horizontalSectionLineWidth = scheduleWidthProperty(
            table,
            "scheduleHorizontalSectionLineWidth",
            3);

        const qreal verticalLineOffset =
            qMax(0, verticalLineWidth - 1) / 2.0;
        const qreal horizontalLineOffset =
            qMax(0, horizontalLineWidth - 1) / 2.0;
        const qreal verticalSectionLineOffset =
            qMax(0, verticalSectionLineWidth - 1) / 2.0;
        const qreal horizontalSectionLineOffset =
            qMax(0, horizontalSectionLineWidth - 1) / 2.0;

        drawScheduleLine(
            painter,
            verticalLineColor,
            verticalLineWidth,
            QPointF(rect.right() - verticalLineOffset, rect.top()),
            QPointF(rect.right() - verticalLineOffset, rect.bottom()));
        drawScheduleLine(
            painter,
            horizontalLineColor,
            horizontalLineWidth,
            QPointF(rect.left(), rect.bottom() - horizontalLineOffset),
            QPointF(rect.right(), rect.bottom() - horizontalLineOffset));

        if (drawRightThick)
        {
            drawScheduleLine(
                painter,
                verticalSectionLineColor,
                verticalSectionLineWidth,
                QPointF(rect.right() - verticalSectionLineOffset, rect.top()),
                QPointF(rect.right() - verticalSectionLineOffset, rect.bottom()));
        }

        if (drawBottomThick)
        {
            drawScheduleLine(
                painter,
                horizontalSectionLineColor,
                horizontalSectionLineWidth,
                QPointF(rect.left(), rect.bottom() - horizontalSectionLineOffset),
                QPointF(rect.right(), rect.bottom() - horizontalSectionLineOffset));
        }

        painter->restore();
    }

    // 時間割セルの背景・文字色・罫線を描画するデリゲート
    class ScheduleCellDelegate : public QStyledItemDelegate
    {
    public:
        // 描画対象の時間割テーブルを親として受け取る
        explicit ScheduleCellDelegate(QObject *parent = nullptr)
            : QStyledItemDelegate(parent)
        {
        }

        // 画面描画にだけ使う関連セルを差し替える
        void setSameStudentCells(QSet<QPair<int, int>> cells)
        {
            sameStudentCells.swap(cells);
        }

        // 時間割セルの背景・文字・罫線を描画する
        void paint(
            QPainter *painter,
            const QStyleOptionViewItem &option,
            const QModelIndex &index) const override
        {
            const QObject *table = parent();
            if (table == nullptr)
            {
                QStyledItemDelegate::paint(painter, option, index);
                return;
            }

            QStyleOptionViewItem itemOption(option);
            initStyleOption(&itemOption, index);

            const bool oddDisplayRow = (index.row() + 1) % 2 == 1;
            const bool selected = itemOption.state & QStyle::State_Selected;
            const bool overCapacity = index.data(OverCapacityRole).toBool();
            const bool sameStudent = sameStudentCells.contains({index.row(), index.column()});
            const QColor sameStudentColor = sameStudent
                ? scheduleColorProperty(table, "scheduleSameStudentCellColor", QColor("#FFC0CB"))
                : QColor();
            const QBrush cellBackground =
                index.data(Qt::BackgroundRole).value<QBrush>();
            const QColor textColor = scheduleColorProperty(
                table,
                oddDisplayRow
                    ? "scheduleOddRowTextColor"
                    : "scheduleTextColor",
                QColor(0, 0, 0));
            itemOption.palette.setColor(QPalette::Text, textColor);

            if (selected)
            {
                const QColor selectedCellColor = scheduleColorProperty(
                    table,
                    "scheduleSelectedCellColor",
                    QColor(30, 58, 138));
                itemOption.palette.setColor(QPalette::Highlight, selectedCellColor);
                itemOption.palette.setColor(
                    QPalette::HighlightedText,
                    scheduleColorProperty(
                        table,
                        "scheduleSelectedCellTextColor",
                        QColor(Qt::white)));
            }

            if (!selected && sameStudent && !overCapacity)
            {
                itemOption.backgroundBrush = QBrush(sameStudentColor);
            }
            else if (!selected && cellBackground.style() != Qt::NoBrush)
            {
                itemOption.backgroundBrush = cellBackground;
            }
            else if (oddDisplayRow && !selected)
            {
                itemOption.backgroundBrush = QBrush(
                    scheduleColorProperty(
                        table,
                        "scheduleOddRowColor",
                        QColor(244, 244, 244)));
            }

            const QWidget *widget = itemOption.widget;
            QStyle *style = widget != nullptr
                                ? widget->style()
                                : QApplication::style();
            style->drawControl(
                QStyle::CE_ItemViewItem,
                &itemOption,
                painter,
                widget);

            // 定員超過と選択・関連表示が重なるときは右端の帯で両方を示す。
            if (overCapacity && (selected || sameStudent))
            {
                constexpr int stripeWidth = 4;
                const QRect stripe(option.rect.right() - stripeWidth - 2,
                                   option.rect.top() + 2, stripeWidth,
                                   option.rect.height() - 4);
                painter->fillRect(stripe.intersected(option.rect),
                                  selected ? cellBackground.color() : sameStudentColor);
            }

            drawScheduleLines(
                table,
                painter,
                option.rect,
                isDayEndColumn(table, index.column()),
                isPeriodEndRow(table, index.row()));
        }

    private:
        QSet<QPair<int, int>> sameStudentCells;
    };

    // 時間割ヘッダーへ区切り線を重ねて描画するビュー
    class ScheduleHeaderView : public QHeaderView
    {
    public:
        // ヘッダーの向きと親テーブルを指定して構築する
        explicit ScheduleHeaderView(Qt::Orientation orientation, QWidget *parent = nullptr)
            : QHeaderView(orientation, parent)
        {
        }

    protected:
        // 標準ヘッダーを描画したあと罫線を重ねる
        void paintSection(
            QPainter *painter,
            const QRect &rect,
            int logicalIndex) const override
        {
            QHeaderView::paintSection(painter, rect, logicalIndex);

            const QObject *table = parent();
            if (table == nullptr)
            {
                return;
            }

            const bool horizontal = orientation() == Qt::Horizontal;
            drawScheduleLines(
                table,
                painter,
                rect,
                horizontal && isDayEndColumn(table, logicalIndex),
                horizontal || isPeriodEndRow(table, logicalIndex));
        }
    };
}

// 時間割タブの描画部品・操作・初期データを設定する
void MainWindow::setupScheduleTab()
{
    ui->scheduleTable->setItemDelegate(
        new ScheduleCellDelegate(ui->scheduleTable));
    ui->scheduleTable->setHorizontalHeader(
        new ScheduleHeaderView(Qt::Horizontal, ui->scheduleTable));
    ui->scheduleTable->setVerticalHeader(
        new ScheduleHeaderView(Qt::Vertical, ui->scheduleTable));

    scheduleTabConnects();
    loadLatestSchedule();
    updateScheduleEditModeUi();
}

// 時間割タブの各操作を対応する処理へ接続する
void MainWindow::scheduleTabConnects()
{
    scheduleDeselectTimer = new QTimer(this);
    scheduleDeselectTimer->setSingleShot(true);
    scheduleDeselectTimer->setTimerType(Qt::PreciseTimer);
    connect(scheduleDeselectTimer, &QTimer::timeout, this, [this]()
    {
        if (scheduleReclickedCell.isValid() &&
            scheduleReclickedCell == ui->scheduleTable->currentIndex())
        {
            logTabEvent("schedule-cell deselect timer");
            loadCell(-1, -1);
        }
    });

    connect(
        ui->scheduleTable,
        &QTableWidget::currentCellChanged,
        this,
        [this](int row, int column)
        {
            loadCell(row, column);
        });
    connect(
        ui->scheduleTable,
        &QTableWidget::cellClicked,
        this,
        [this](int row, int column)
        {
            if (scheduleReclickedCell.row() == row && scheduleReclickedCell.column() == column)
            {
                scheduleDeselectTimer->start(QApplication::doubleClickInterval());
            }
        });
    connect(
        ui->scheduleTable,
        &QTableWidget::cellDoubleClicked,
        this,
        [this](int, int)
        {
            scheduleDeselectTimer->stop();
            scheduleReclickedCell = QPersistentModelIndex();
            printSelectedCellGuidanceReport();
        });
    connect(ui->scheduleTable, &QTableWidget::itemSelectionChanged, this, [this]()
    {
        // Ctrl+Spaceなどで選択だけが解除された場合も、操作終了後に現在位置を解除する。
        if (!ui->scheduleTable->selectionModel()->hasSelection())
        {
            QTimer::singleShot(0, this, [this]()
            {
                if (!scheduleDeselectTimer->isActive() &&
                    ui->scheduleTable->currentIndex().isValid() &&
                    !ui->scheduleTable->selectionModel()->hasSelection())
                {
                    loadCell(-1, -1);
                }
            });
        }
    });

    connect(
        ui->applyCellButton,
        &QPushButton::clicked,
        this,
        [this]()
        {
            updateCell();
        });
    connect(ui->clearCellButton, &QPushButton::clicked, this, &MainWindow::clearCell);
    connect(ui->addTeacherColumnButton, &QPushButton::clicked, this, &MainWindow::addTeacherColumn);
    connect(ui->removeTeacherColumnButton, &QPushButton::clicked, this, &MainWindow::removeTeacherColumn);
    connect(ui->renameTeacherColumnButton, &QPushButton::clicked, this, &MainWindow::renameTeacherColumn);
    connect(ui->copyCellButton, &QPushButton::clicked, this, &MainWindow::copyCell);
    connect(ui->pasteCellButton, &QPushButton::clicked, this, &MainWindow::pasteCell);
    connect(ui->cutCellButton, &QPushButton::clicked, this, &MainWindow::cutCell);
    connect(
        ui->selectedCellGuidanceReportButton,
        &QPushButton::clicked,
        this,
        &MainWindow::showSelectedCellGuidanceReportPrintPreview);

    connect(
        ui->saveScheduleButton,
        &QPushButton::clicked,
        this,
        [this]()
        {
            saveScheduleFromUi();
        });
    connect(ui->loadScheduleButton, &QPushButton::clicked, this, &MainWindow::loadScheduleButton);

    connect(ui->lastWeekButton, &QPushButton::clicked, this, &MainWindow::showLastWeek);
    connect(ui->thisWeekButton, &QPushButton::clicked, this, &MainWindow::showThisWeek);
    connect(ui->nextWeekButton, &QPushButton::clicked, this, &MainWindow::showNextWeek);
    connect(ui->copyToThisWeek, &QPushButton::clicked, this, &MainWindow::copyCurrentWeekToNextWeek);
    connect(
        ui->copySelectedWeekToCurrentWeekButton,
        &QPushButton::clicked,
        this,
        &MainWindow::copySelectedWeekToCurrentWeek);

    for (QComboBox *comboBox : {ui->student1GradeComboBox, ui->student1ComboBox, ui->student1SubjectComboBox})
    {
        connect(comboBox, &QComboBox::currentTextChanged, this, [this, comboBox]()
        {
            if (isLoadingCell) return;

            // 連動中の変更は処理せず、保存に失敗した場合は切り替え前の選択へ戻す。
            const QScopedValueRollback<bool> loading(isLoadingCell, true);
            if (!saveLessonMemo())
            {
                ui->student1GradeComboBox->setCurrentText(lessonMemoTarget.grade);
                ui->student1ComboBox->setCurrentText(lessonMemoTarget.name);
                ui->student1SubjectComboBox->setCurrentText(lessonMemoTarget.subject);
                return;
            }

            const QString grade = ui->student1GradeComboBox->currentText();
            if (comboBox == ui->student1GradeComboBox)
            {
                updateStudentComboBox(ui->student1ComboBox, grade);
            }
            if (comboBox != ui->student1SubjectComboBox)
            {
                updateSubjectComboBoxForStudent(ui->student1SubjectComboBox, grade, ui->student1ComboBox->currentText());
            }

            scheduleEditorDirty = true;
            invalidatedScheduleDraft = false;
            refreshLessonMemo();
        });
    }

    connect(
        ui->lessonMaxStudentsSpinBox,
        qOverload<int>(&QSpinBox::valueChanged),
        this,
        [this](int)
        {
            if (isLoadingCell || scheduleEditLocked) return;
            scheduleEditorDirty = true;
            // 人数の変更だけで、入力途中の授業を確定しない。
            if (saveLessonMemo()) applyScheduleEditor(true);
        });

    connect(ui->undoButton, &QPushButton::clicked, this, &MainWindow::undoCellEdit);
    connect(ui->redoButton, &QPushButton::clicked, this, &MainWindow::redoCellEdit);

}

// 現在の編集モードに合わせて入力欄と表示を更新する
void MainWindow::updateScheduleEditModeUi()
{
    updateScheduleCellActions();

    const QString blockedToolTip = scheduleEditLocked
                                       ? "閲覧モード中は変更できません"
                                       : QString();
    const QVector<QPushButton *> editButtons = {
        ui->addTeacherColumnButton,
        ui->removeTeacherColumnButton,
        ui->renameTeacherColumnButton,
        ui->clearCellButton,
        ui->pasteCellButton,
        ui->cutCellButton,
        ui->undoButton,
        ui->redoButton,
        ui->copyToThisWeek,
        ui->copySelectedWeekToCurrentWeekButton};

    for (QPushButton *button : editButtons)
    {
        button->setToolTip(blockedToolTip);
    }

    ui->applyCellButton->setText(scheduleEditLocked ? "メモを反映" : "表に反映");
    ui->applyCellButton->setToolTip(
        scheduleEditLocked ? "選択中の生徒・教科の授業メモを保存します" : QString());
    ui->student1MemoTextEdit->setToolTip("同じ生徒・教科の授業で共通のメモです");
}

// セルを選択しているときだけ、そのセルを対象とする操作を有効にする
void MainWindow::updateScheduleCellActions()
{
    const bool hasCell = isValidCellIndex(selectedRow, selectedColumn);
    const bool editable = hasCell && !scheduleEditLocked && currentWeek.monday.isValid();

    ui->teacherComboBox->setEnabled(editable);
    ui->student1GradeComboBox->setEnabled(editable);
    ui->student1ComboBox->setEnabled(editable);
    ui->student1SubjectComboBox->setEnabled(editable);
    ui->lessonMaxStudentsSpinBox->setEnabled(editable);
    ui->applyCellButton->setEnabled(hasCell && (!scheduleEditLocked || ui->student1MemoTextEdit->isEnabled()));
    ui->copyCellButton->setEnabled(hasCell);
    ui->cutCellButton->setEnabled(hasCell);
    ui->pasteCellButton->setEnabled(hasCell);
    ui->clearCellButton->setEnabled(hasCell);
    ui->removeTeacherColumnButton->setEnabled(hasCell);
    ui->renameTeacherColumnButton->setEnabled(hasCell);
    ui->selectedCellGuidanceReportButton->setEnabled(hasCell);
    ui->actionCopyCell->setEnabled(hasCell);
    ui->actionCutCell->setEnabled(hasCell);
    ui->actionPasteCell->setEnabled(hasCell);
    ui->actionClearCell->setEnabled(hasCell);
    ui->actionSelectedCellGuidanceReport->setEnabled(hasCell);
}

// 閲覧モードから切り替えを案内し、最初に試みた操作は常に中止する。
bool MainWindow::ensureEditMode(const QString &operationName)
{
    if (!scheduleEditLocked)
    {
        return true;
    }

    QDialog dialog(this);
    dialog.setWindowTitle("閲覧モード");
    auto *message = new QLabel(QString("閲覧モードです。\n%1は実行できません。").arg(operationName), &dialog);
    auto *close = new QPushButton("閉じる", &dialog);
    auto *edit = new QPushButton(scheduleEditConfirmOnUnlock == EditPassword::Password
        ? "パスワードを入力する" : "編集モードにする", &dialog);
    close->setDefault(true);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(close);
    buttons->addStretch();
    buttons->addWidget(edit);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(message);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(edit, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (dialog.exec() == QDialog::Accepted)
    {
        requestEditMode();
    }
    return false;
}

// 時間割の変更には編集モードと有効な週の両方が必要。
bool MainWindow::ensureScheduleEditable(const QString &operationName)
{
    if (!ensureEditMode(operationName))
    {
        return false;
    }
    if (!currentWeek.monday.isValid())
    {
        QMessageBox::warning(this, "時間割を開いてください", "時間割を正常に読み込むか、今週など別の週を開いてから操作してください。");
        return false;
    }
    return true;
}

// 画面の時間割をファイルへ保存する
void MainWindow::saveScheduleFromUi()
{
    saveScheduleToFile();
}

// 現在の時間割データからテーブル全体を再構築する
void MainWindow::renderTable(bool preserveSelection)
{
    // 表を組み替えている間は、選択シグナルで編集欄を読み書きしない。
    const QSignalBlocker tableSignals(ui->scheduleTable);
    if (!preserveSelection)
    {
        selectedRow = -1;
        selectedColumn = -1;
        scheduleEditorDirty = false;
        heldScheduleInput = false;
        invalidatedScheduleDraft = false;
    }
    const int horizontalPosition = ui->scheduleTable->horizontalScrollBar()->value();
    const int verticalPosition = ui->scheduleTable->verticalScrollBar()->value();

    QStringList horizontalHeaders;
    QStringList verticalHeaders;
    int totalColumns = 0;

    for (int dayIndex = 0; dayIndex < currentWeek.columns.size(); ++dayIndex)
    {
        for (int teacherIndex = 0; teacherIndex < currentWeek.columns[dayIndex].size(); ++teacherIndex)
        {
            QString dayText;

            if (teacherIndex == 0)
            {
                const QDate date = currentWeek.monday.addDays(DataIntegrity::calendarDayOffset(currentWeek.days.value(dayIndex)));
                dayText = QString("%1\t%2")
                              .arg(date.toString("M/d"))
                              .arg(currentWeek.days.value(dayIndex));
            }

            const QString teacherName =
                currentWeek.columns[dayIndex][teacherIndex].teacherName.trimmed();

            horizontalHeaders << QString("%1\n%2")
                                     .arg(dayText, teacherName.isEmpty() ? "講師未設定" : teacherName);

            ++totalColumns;
        }
    }

    for (const QString &period : currentWeek.periods)
    {
        verticalHeaders << period;

        for (int studentIndex = 1; studentIndex < MaxStudentPerTeacher; ++studentIndex)
        {
            verticalHeaders << "";
        }
    }

    ui->scheduleTable->clear();
    ui->scheduleTable->setColumnCount(totalColumns);
    ui->scheduleTable->setRowCount(tableRowCount());
    ui->scheduleTable->setHorizontalHeaderLabels(horizontalHeaders);
    ui->scheduleTable->setVerticalHeaderLabels(verticalHeaders);

    QVariantList dayEndColumns;
    int firstColumn = 0;

    for (const QVector<TeacherColumn> &daySchedule : currentWeek.columns)
    {
        firstColumn += daySchedule.size();

        if (firstColumn > 0)
        {
            dayEndColumns.append(firstColumn - 1);
        }
    }

    ui->scheduleTable->setProperty("dayEndColumns", dayEndColumns);
    ui->scheduleTable->setProperty("maxStudentPerTeacher", MaxStudentPerTeacher);
    ui->scheduleTable->setProperty("scheduleOddRowColor", scheduleOddRowColor);
    ui->scheduleTable->setProperty("scheduleEmptyCellColor", scheduleEmptyCellColor);
    ui->scheduleTable->setProperty(
        "scheduleOddRowEmptyCellColor",
        scheduleOddRowEmptyCellColor);
    ui->scheduleTable->setProperty(
        "scheduleOverCapacityCellColor",
        scheduleOverCapacityCellColor);
    ui->scheduleTable->setProperty(
        "scheduleSelectedCellColor",
        scheduleSelectedCellColor);
    ui->scheduleTable->setProperty("scheduleSameStudentCellColor", scheduleSameStudentCellColor);
    ui->scheduleTable->setProperty(
        "scheduleSelectedCellTextColor",
        scheduleSelectedCellTextColor);
    ui->scheduleTable->setProperty("scheduleTextColor", scheduleTextColor);
    ui->scheduleTable->setProperty("scheduleOddRowTextColor", scheduleOddRowTextColor);
    ui->scheduleTable->setProperty("scheduleVerticalLineColor", scheduleVerticalLineColor);
    ui->scheduleTable->setProperty("scheduleVerticalLineWidth", scheduleVerticalLineWidth);
    ui->scheduleTable->setProperty("scheduleHorizontalLineColor", scheduleHorizontalLineColor);
    ui->scheduleTable->setProperty("scheduleHorizontalLineWidth", scheduleHorizontalLineWidth);
    ui->scheduleTable->setProperty(
        "scheduleVerticalSectionLineColor",
        scheduleVerticalSectionLineColor);
    ui->scheduleTable->setProperty(
        "scheduleVerticalSectionLineWidth",
        scheduleVerticalSectionLineWidth);
    ui->scheduleTable->setProperty(
        "scheduleHorizontalSectionLineColor",
        scheduleHorizontalSectionLineColor);
    ui->scheduleTable->setProperty(
        "scheduleHorizontalSectionLineWidth",
        scheduleHorizontalSectionLineWidth);

    QFont tableFont = ui->scheduleTable->font();
    tableFont.setPointSize(scheduleDisplayFontPointSize);
    ui->scheduleTable->setFont(tableFont);

    QFont headerFont = ui->scheduleTable->horizontalHeader()->font();
    headerFont.setPointSize(scheduleDisplayHeaderFontPointSize);
    ui->scheduleTable->horizontalHeader()->setFont(headerFont);
    ui->scheduleTable->verticalHeader()->setFont(headerFont);

    ui->scheduleTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    ui->scheduleTable->horizontalHeader()->setDefaultSectionSize(cellSectionSize);
    ui->scheduleTable->horizontalHeader()->setMinimumHeight(scheduleDisplayHeaderHeight);
    ui->scheduleTable->horizontalHeader()->setFixedHeight(scheduleDisplayHeaderHeight);
    ui->scheduleTable->verticalHeader()->setFixedWidth(scheduleDisplayTimeHeaderWidth);

    if (scheduleDisplayCellHeight <= 0)
    {
        ui->scheduleTable->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    }
    else
    {
        ui->scheduleTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        ui->scheduleTable->verticalHeader()->setDefaultSectionSize(scheduleDisplayCellHeight);
    }

    ui->scheduleTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->scheduleTable->setSelectionMode(QAbstractItemView::SingleSelection);
    ui->scheduleTable->setSelectionBehavior(QAbstractItemView::SelectItems);
    ui->scheduleTable->setWordWrap(true);
    ui->scheduleTable->setShowGrid(false);
    ui->scheduleTable->setStyleSheet(
        "QHeaderView::section {"
        "  border: none;"
        "  padding: 4px;"
        "}"
        "QTableWidget {"
        "  background: white;"
        "}");

    for (int row = 0; row < tableRowCount(); ++row)
    {
        for (int column = 0; column < totalColumns; ++column)
        {
            auto *item = new QTableWidgetItem;
            item->setTextAlignment(Qt::AlignTop | Qt::AlignLeft);
            ui->scheduleTable->setItem(row, column, item);
            renderCell(row, column);
        }
    }

    if (preserveSelection && isValidCellIndex(selectedRow, selectedColumn))
    {
        ui->scheduleTable->setCurrentCell(selectedRow, selectedColumn, QItemSelectionModel::ClearAndSelect);
        ui->scheduleTable->horizontalScrollBar()->setValue(horizontalPosition);
        ui->scheduleTable->verticalScrollBar()->setValue(verticalPosition);
        updateSameStudentHighlight();
    }
    else if (!preserveSelection && totalColumns > 0 && tableRowCount() > 0)
    {
        loadCell(0, 0);
    }
    else
    {
        loadCell(-1, -1);
    }
    updateScheduleEditModeUi();
    renderStudentScheduleList();
}

// 各曜日へ新しい講師列を追加する
void MainWindow::addTeacherColumn()
{
    if (!ensureScheduleEditable("講師の追加"))
    {
        return;
    }

    const int oldRow = qMax(0, selectedRow);
    if (!updateCell()) return;

    if (!confirmClearCellEditHistory("講師の追加"))
    {
        return;
    }

    int dayIndex = dayIndexFromColumn(selectedColumn);

    if (dayIndex < 0 || dayIndex >= currentWeek.columns.size())
    {
        dayIndex = 0;
    }

    if (dayIndex < 0 || dayIndex >= currentWeek.columns.size())
    {
        return;
    }

    TeacherColumn newColumn;
    initializeTeacherLessons(newColumn);

    currentWeek.columns[dayIndex].append(newColumn);

    renderTable();
    clearCellEditHistory();

    const int newColumnIndex = firstColumnOfDay(dayIndex) + currentWeek.columns[dayIndex].size() - 1;

    loadCell(oldRow, newColumnIndex);
}

// 選択中の講師列を確認後に削除する
void MainWindow::removeTeacherColumn()
{
    if (!ensureScheduleEditable("講師の削除"))
    {
        return;
    }

    const int oldRow = selectedRow;
    if (!updateCell()) return;

    if (!confirmClearCellEditHistory("講師の削除"))
    {
        return;
    }

    const int dayIndex = dayIndexFromColumn(selectedColumn);
    const int teacherIndex = teacherIndexFromColumn(selectedColumn);

    if (dayIndex < 0 || teacherIndex < 0)
    {
        return;
    }

    const TeacherColumn &removed = currentWeek.columns[dayIndex][teacherIndex];
    int lessonCount = 0;
    for (const auto &period : removed.lessons)
        for (const LessonData &lesson : period) if (!lessonDataIsEmpty(lesson)) ++lessonCount;
    if (QMessageBox::question(this, "講師列の削除",
            QString("%1・%2 の列と授業 %3 件を削除します。続けますか？")
                .arg(currentWeek.days.value(dayIndex), removed.teacherName).arg(lessonCount),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
        !backupCurrentSchedule()) return;

    const auto before = sentStudentScheduleEntries();
    if (currentWeek.columns[dayIndex].size() <= 1)
    {
        TeacherColumn &teacher = currentWeek.columns[dayIndex][0];
        teacher.teacherName.clear();
        initializeTeacherLessons(teacher);

        clearChangedStudentSchedules(before);
        renderTable();
        clearCellEditHistory();

        const int column = firstColumnOfDay(dayIndex);
        selectedRow = -1;
        selectedColumn = -1;
        loadCell(0, column);
        return;
    }

    currentWeek.columns[dayIndex].removeAt(teacherIndex);

    clearChangedStudentSchedules(before);
    renderTable();
    clearCellEditHistory();

    const int newSelectedColumn = firstColumnOfDay(dayIndex);
    selectedRow = -1;
    selectedColumn = -1;
    loadCell(oldRow, newSelectedColumn);
}

// 選択中の講師列名を編集欄の講師名へ変更する
void MainWindow::renameTeacherColumn()
{
    if (!ensureScheduleEditable("講師名の変更"))
    {
        return;
    }

    if (!updateCell()) return;

    if (!confirmClearCellEditHistory("講師名の変更"))
    {
        return;
    }

    const int oldRow = selectedRow;
    const int dayIndex = dayIndexFromColumn(selectedColumn);
    const int teacherIndex = teacherIndexFromColumn(selectedColumn);

    if (dayIndex < 0 || teacherIndex < 0)
    {
        return;
    }

    currentWeek.columns[dayIndex][teacherIndex].teacherName =
        ui->teacherComboBox->currentText().trimmed();

    const int newColumn = firstColumnOfDay(dayIndex) + teacherIndex;

    renderTable();
    clearCellEditHistory();

    loadCell(oldRow, newColumn);
}

// 行列が現在の時間割データ内の有効なセルか確認する
bool MainWindow::isValidCellIndex(int row, int column)
{
    if (row < 0 || row >= tableRowCount() ||
        column < 0 || column >= ui->scheduleTable->columnCount())
    {
        return false;
    }

    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const int periodIndex = periodIndexFromTableRow(row);
    const int studentIndex = studentIndexFromTableRow(row);

    if (dayIndex < 0 || dayIndex >= currentWeek.columns.size() ||
        teacherIndex < 0 || teacherIndex >= currentWeek.columns[dayIndex].size() ||
        periodIndex < 0 || periodIndex >= currentWeek.periods.size() ||
        studentIndex < 0 || studentIndex >= MaxStudentPerTeacher)
    {
        return false;
    }

    if (periodIndex >= currentWeek.columns[dayIndex][teacherIndex].lessons.size() ||
        studentIndex >= currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex].size())
    {
        return false;
    }

    return true;
}

// 直前の編集を反映して指定セルを編集欄へ読み込む
void MainWindow::loadCell(int row, int column)
{
    if (switchingScheduleCell) return;
    const QScopedValueRollback<bool> switching(switchingScheduleCell, true);
    scheduleDeselectTimer->stop();
    scheduleReclickedCell = QPersistentModelIndex();

    // 同じセルを再表示する場合は、保持中の入力欄をそのまま使う。
    const bool sameCellWithHeldInput = heldScheduleInput && row == selectedRow && column == selectedColumn;
    const bool canSwitch = !sameCellWithHeldInput && !savingLessonMemo &&
        (!heldScheduleInput || confirmDiscardHeldInput("選択を切り替え")) && updateCell();
    if (!canSwitch)
    {
        row = selectedRow;
        column = selectedColumn;
    }

    const bool hasCell = isValidCellIndex(row, column);
    selectedRow = hasCell ? row : -1;
    selectedColumn = hasCell ? column : -1;
    {
        const QSignalBlocker tableSignals(ui->scheduleTable);
        if (hasCell)
        {
            ui->scheduleTable->setCurrentCell(row, column, QItemSelectionModel::ClearAndSelect);
        }
        else
        {
            // 選択範囲とキーボード操作の基準になる現在位置を両方解除する。
            ui->scheduleTable->selectionModel()->clear();
        }
    }

    if (!canSwitch) return;

    heldScheduleInput = false;
    invalidatedScheduleDraft = false;
    isLoadingCell = true;

    if (!hasCell)
    {
        ui->teacherComboBox->setCurrentIndex(-1);
        ui->student1GradeComboBox->setCurrentIndex(-1);
        ui->student1ComboBox->setCurrentIndex(-1);
        ui->student1SubjectComboBox->setCurrentIndex(-1);
        ui->lessonMaxStudentsSpinBox->setValue(MaxStudentPerTeacher);
        isLoadingCell = false;
        scheduleEditorDirty = false;
        refreshLessonMemo();
        updateSameStudentHighlight();
        return;
    }

    updateScheduleGradeComboBox({});
    updateTeacherComboBox(ui->teacherComboBox);

    ui->student1SubjectComboBox->clear();
    ui->student1SubjectComboBox->addItem("");

    updateStudentComboBox(
        ui->student1ComboBox,
        ui->student1GradeComboBox->currentText());
    updateSubjectComboBoxForStudent(
        ui->student1SubjectComboBox,
        ui->student1GradeComboBox->currentText(),
        ui->student1ComboBox->currentText());

    renderEntry();

    isLoadingCell = false;
    scheduleEditorDirty = false;
    updateSameStudentHighlight();
}

// 表示中の週の授業一覧から、同じ学年・氏名の授業を表示座標へ変換する
void MainWindow::updateSameStudentHighlight()
{
    QSet<QPair<int, int>> cells;
    if (isValidCellIndex(selectedRow, selectedColumn))
    {
        const LessonData &selectedLesson =
            currentWeek.columns[dayIndexFromColumn(selectedColumn)][teacherIndexFromColumn(selectedColumn)]
                .lessons[periodIndexFromTableRow(selectedRow)][studentIndexFromTableRow(selectedRow)];

        // 学年と氏名がそろっていれば、過去の時間割に残る生徒も照合できる。
        if (!selectedLesson.studentGrade.trimmed().isEmpty() &&
            !selectedLesson.studentName.trimmed().isEmpty())
        {
            const QVector<LessonRecord> entries = scheduleEntries();
            for (const LessonRecord &entry : entries)
            {
                if (!entry.belongsToStudent(selectedLesson.studentGrade, selectedLesson.studentName))
                {
                    continue;
                }

                const int row = tableRowOf(entry.periodIndex, entry.studentIndex);
                const int column = firstColumnOfDay(entry.dayIndex) + entry.teacherIndex;
                if (row != selectedRow || column != selectedColumn)
                {
                    cells.insert({row, column});
                }
            }
        }
    }

    auto *delegate = static_cast<ScheduleCellDelegate *>(ui->scheduleTable->itemDelegate());
    delegate->setSameStudentCells(std::move(cells));
    ui->scheduleTable->viewport()->update();
}

// 編集中の共通メモを保存してから、時間割に属する入力だけをセルに反映する。
bool MainWindow::updateCell()
{
    if (isLoadingCell) return true;
    if (!saveLessonMemo()) return false;
    return EditorSave::actionFor(applyScheduleEditor()) != EditorSave::Action::Abort;
}

// 選択中のセルの登録内容を参照する。
const LessonData &MainWindow::selectedScheduleLesson() const
{
    return currentWeek.columns[dayIndexFromColumn(selectedColumn)][teacherIndexFromColumn(selectedColumn)]
        .lessons[periodIndexFromTableRow(selectedRow)][studentIndexFromTableRow(selectedRow)];
}

// 編集欄から授業を作る。空のセルには人数を保存しない。
LessonData MainWindow::scheduleLessonFromEditor() const
{
    LessonData lesson;
    lesson.studentName = ui->student1ComboBox->currentText();
    lesson.studentGrade = ui->student1GradeComboBox->currentText();
    lesson.subject = ui->student1SubjectComboBox->currentText();

    if (!lessonDataIsEmpty(lesson))
    {
        const int capacity = ui->lessonMaxStudentsSpinBox->value();
        lesson.maxStudents = capacity >= MaxStudentPerTeacher ? 0 : qBound(1, capacity, MaxStudentPerTeacher);
    }
    return lesson;
}

// 自動保存では入力途中の授業を除外し、編集欄に残す。
MainWindow::EditorSaveResult MainWindow::applyScheduleEditor(bool validateInput)
{
    if (scheduleEditLocked || !scheduleEditorDirty) return EditorSaveResult::Unchanged;
    if (!currentWeek.monday.isValid() || !isValidCellIndex(selectedRow, selectedColumn))
        return EditorSaveResult::Unchanged;

    const LessonData before = selectedScheduleLesson();
    const LessonData after = scheduleLessonFromEditor();
    if (lessonDataEquals(before, after))
    {
        scheduleEditorDirty = false;
        invalidatedScheduleDraft = false;
        return EditorSaveResult::Unchanged;
    }
    if (validateInput && (invalidatedScheduleDraft || (!lessonDataIsEmpty(after) &&
        (after.studentGrade.trimmed().isEmpty() || lessonDataIsIncomplete(after.studentName, after.subject)))))
        return EditorSaveResult::InvalidInput;

    if (!setLessonAtCell(selectedRow, selectedColumn, after))
    {
        QMessageBox::warning(this, "反映エラー", "編集中の授業を時間割に反映できませんでした。");
        return EditorSaveResult::Error;
    }
    scheduleEditorDirty = false;
    invalidatedScheduleDraft = false;
    pushCellEdit(selectedRow, selectedColumn, before, after);

    const int firstRow = tableRowOf(periodIndexFromTableRow(selectedRow), 0);
    for (int studentRow = 0; studentRow < MaxStudentPerTeacher; ++studentRow)
    {
        renderCell(firstRow + studentRow, selectedColumn);
    }

    updateSameStudentHighlight();
    return EditorSaveResult::Saved;
}

// 選択中のセルと学年・生徒・教科から、現在の共通メモを表示する。
void MainWindow::refreshLessonMemo()
{
    lessonMemoTarget = {
        ui->student1GradeComboBox->currentText(),
        ui->student1ComboBox->currentText(),
        ui->student1SubjectComboBox->currentText()
    };
    if (scheduleEditLocked && heldScheduleInput && isValidCellIndex(selectedRow, selectedColumn))
    {
        // 閲覧中の授業メモは、保持した入力の生徒ではなく登録済みの授業に対して編集する。
        const auto &lesson = selectedScheduleLesson();
        lessonMemoTarget = {lesson.studentGrade, lesson.studentName, lesson.subject};
    }

    const StudentSubjectData *subject = nullptr;
    if (isValidCellIndex(selectedRow, selectedColumn))
    {
        const auto &[grade, name, subjectName] = lessonMemoTarget;
        subject = studentSubjectFor(grade, name, subjectName);
    }

    ui->student1MemoTextEdit->setPlainText(subject ? subject->lessonMemo : QString());
    displayedLessonMemo = ui->student1MemoTextEdit->toPlainText();
    ui->student1MemoTextEdit->setEnabled(subject != nullptr);
    updateScheduleCellActions();
}

// 未変更のメモは書き込まず、保存に失敗した場合は入力を残す。
bool MainWindow::saveLessonMemo()
{
    const QString input = ui->student1MemoTextEdit->toPlainText();
    if (input == displayedLessonMemo) return true;
    if (savingLessonMemo) return false;

    // 保存エラーのダイアログを閉じるまでは、同じ入力の保存を重ねない。
    const QScopedValueRollback<bool> saving(savingLessonMemo, true);
    const auto &[grade, name, subject] = lessonMemoTarget;
    if (!studentSubjectFor(grade, name, subject))
    {
        QMessageBox::warning(this, "保存エラー", "授業メモの保存先となる生徒・教科を確認できませんでした。");
        return false;
    }
    if (!saveStudentSubjectLessonMemo(grade, name, subject, input)) return false;

    displayedLessonMemo = input;
    statusBar()->showMessage("授業メモを保存しました", 2000);
    return true;
}

// 指定セルの文字列と背景色を授業データから描画する
void MainWindow::renderCell(int row, int column)
{
    if (!isValidCellIndex(row, column))
    {
        return;
    }

    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const int periodIndex = periodIndexFromTableRow(row);
    const int studentIndex = studentIndexFromTableRow(row);

    auto *item = ui->scheduleTable->item(row, column);
    if (item != nullptr)
    {
        const LessonData &lesson =
            currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];
        item->setText(
            cellTextFromData(lesson));

        const bool overCapacity = studentIndex >= lessonMaxStudentsAt(dayIndex, teacherIndex, periodIndex);
        item->setData(OverCapacityRole, overCapacity);
        if (overCapacity)
        {
            item->setBackground(QBrush(QColor(scheduleOverCapacityCellColor)));
        }
        else if (lessonDataIsIncomplete(lesson.studentName, lesson.subject))
        {
            const bool oddDisplayRow = (row + 1) % 2 == 1;
            item->setBackground(
                QBrush(
                    QColor(
                        oddDisplayRow
                            ? scheduleOddRowEmptyCellColor
                            : scheduleEmptyCellColor)));
        }
        else
        {
            item->setData(Qt::BackgroundRole, QVariant());
        }
    }
}

// 選択中セルの授業データを空にして履歴へ記録する
void MainWindow::clearCell()
{
    if (!ensureScheduleEditable("セルを空にする操作"))
    {
        return;
    }

    if (!isValidCellIndex(selectedRow, selectedColumn))
    {
        return;
    }

    if (!saveLessonMemo()) return;

    const int dayIndex = dayIndexFromColumn(selectedColumn);
    const int teacherIndex = teacherIndexFromColumn(selectedColumn);
    const int periodIndex = periodIndexFromTableRow(selectedRow);
    const int studentIndex = studentIndexFromTableRow(selectedRow);

    const LessonData before =
        currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];

    const LessonData after;

    if (lessonDataEquals(before, after))
    {
        return;
    }

    setLessonAtCell(selectedRow, selectedColumn, after);

    pushCellEdit(selectedRow, selectedColumn, before, after);

    renderEntry();

    const int firstRow = tableRowOf(periodIndex, 0);

    for (int studentRow = 0; studentRow < MaxStudentPerTeacher; ++studentRow)
    {
        renderCell(firstRow + studentRow, selectedColumn);
    }
    updateSameStudentHighlight();
}

// 選択中セルの授業データを編集欄へ表示する
void MainWindow::renderEntry()
{
    if (!isValidCellIndex(selectedRow, selectedColumn))
    {
        return;
    }

    const int dayIndex = dayIndexFromColumn(selectedColumn);
    const int teacherIndex = teacherIndexFromColumn(selectedColumn);
    const int periodIndex = periodIndexFromTableRow(selectedRow);
    const int studentIndex = studentIndexFromTableRow(selectedRow);

    const TeacherColumn &teacher = currentWeek.columns[dayIndex][teacherIndex];
    const LessonData &lesson = teacher.lessons[periodIndex][studentIndex];

    const bool wasLoadingCell = isLoadingCell;
    isLoadingCell = true;

    if (ui->teacherComboBox->findText(teacher.teacherName) < 0) ui->teacherComboBox->addItem(teacher.teacherName);
    if (ui->student1GradeComboBox->findText(lesson.studentGrade) < 0) ui->student1GradeComboBox->addItem(lesson.studentGrade);
    ui->teacherComboBox->setCurrentText(teacher.teacherName);
    ui->student1GradeComboBox->setCurrentText(lesson.studentGrade);
    updateStudentComboBox(ui->student1ComboBox, lesson.studentGrade);
    if (!lesson.studentName.trimmed().isEmpty() &&
        ui->student1ComboBox->findText(lesson.studentName) < 0)
    {
        ui->student1ComboBox->addItem(lesson.studentName);
    }
    ui->student1ComboBox->setCurrentText(lesson.studentName);
    updateSubjectComboBoxForStudent(
        ui->student1SubjectComboBox,
        lesson.studentGrade,
        lesson.studentName);

    if (!lesson.subject.trimmed().isEmpty() &&
        ui->student1SubjectComboBox->findText(lesson.subject) < 0)
    {
        ui->student1SubjectComboBox->addItem(lesson.subject);
    }

    ui->student1SubjectComboBox->setCurrentText(lesson.subject);
    ui->lessonMaxStudentsSpinBox->setMaximum(qMax(1, MaxStudentPerTeacher));
    ui->lessonMaxStudentsSpinBox->setValue(
        lesson.maxStudents > 0
            ? qBound(1, lesson.maxStudents, MaxStudentPerTeacher)
            : MaxStudentPerTeacher);

    isLoadingCell = wasLoadingCell;
    scheduleEditorDirty = false;
    refreshLessonMemo();
}

// 選択中セルの授業データをクリップボードへコピーする
void MainWindow::copyCell()
{
    if (!updateCell()) return;
    pendingSentStudentCutDepth = 0;
    const QString json = lessonToJson(selectedRow, selectedColumn);

    if (json.isEmpty())
    {
        return;
    }

    QApplication::clipboard()->setText(json);
    statusBar()->showMessage("コピーしました", 2000);
}

// クリップボードの授業データを選択中セルへ貼り付ける
void MainWindow::pasteCell()
{
    if (!ensureScheduleEditable("セルの貼り付け"))
    {
        return;
    }

    if (!isValidCellIndex(selectedRow, selectedColumn))
    {
        return;
    }

    const int dayIndex = dayIndexFromColumn(selectedColumn);
    const int teacherIndex = teacherIndexFromColumn(selectedColumn);
    const int periodIndex = periodIndexFromTableRow(selectedRow);
    const int studentIndex = studentIndexFromTableRow(selectedRow);

    const QString json = QApplication::clipboard()->text();
    if (json.trimmed().isEmpty())
    {
        statusBar()->showMessage("貼り付けるセルデータがありません", 2000);
        return;
    }

    const auto decoded = ScheduleWeekJson::decodeLesson(json.toUtf8());
    if (!decoded || decoded->maxStudents > MaxStudentPerTeacher)
    {
        statusBar()->showMessage("貼り付けできるセルデータではありません。セルは変更していません。", 4000);
        return;
    }

    if (!updateCell()) return;
    const LessonData &after = *decoded;
    const LessonData before =
        currentWeek.columns[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];

    if (lessonDataEquals(before, after))
    {
        return;
    }

    bool sameTimeTeacherMove = false;
    if (pendingSentStudentCutDepth > 0 && pendingSentStudentCutDepth == undoStack.size())
    {
        const CellEditCommand &cut = undoStack.constLast();
        sameTimeTeacherMove = lessonDataEquals(cut.before, after) &&
            dayIndexFromColumn(cut.column) == dayIndex && (cut.row != selectedRow || cut.column != selectedColumn) &&
            periodIndexFromTableRow(cut.row) == periodIndex &&
            (before.studentGrade != after.studentGrade || before.studentName != after.studentName);
    }
    pendingSentStudentCutDepth = 0;

    setLessonAtCell(selectedRow, selectedColumn, after);
    // 直前に切り取った授業を別の講師の同じ日時へ移したときは、通知内容が元に戻る。
    if (sameTimeTeacherMove)
    {
        currentWeek.sentStudents.add(after.studentGrade, after.studentName);
        renderStudentScheduleList();
    }

    pushCellEdit(selectedRow, selectedColumn, before, after);

    int oldselectedRow = selectedRow;
    int oldselectedColumn = selectedColumn;
    selectedRow = -1;
    selectedColumn = -1;

    const int firstRow = tableRowOf(periodIndex, 0);

    for (int studentRow = 0; studentRow < MaxStudentPerTeacher; ++studentRow)
    {
        renderCell(firstRow + studentRow, oldselectedColumn);
    }

    loadCell(oldselectedRow, oldselectedColumn);

    statusBar()->showMessage("貼り付けました", 2000);
}

// 選択中セルをコピーしてから空にする
void MainWindow::cutCell()
{
    if (!ensureScheduleEditable("セルの切り取り"))
    {
        return;
    }

    if (!updateCell()) return;
    copyCell();
    const qsizetype previousDepth = undoStack.size();
    const auto cut = ScheduleWeekJson::decodeLesson(lessonToJson(selectedRow, selectedColumn).toUtf8());
    const bool wasSent = cut && currentWeek.sentStudents.contains(cut->studentGrade, cut->studentName);
    clearCell();
    if (wasSent && undoStack.size() > previousDepth)
        pendingSentStudentCutDepth = undoStack.size();
}

// 生徒がいる学年を並べ、旧時間割で選択中の学年も表示できるようにする。
void MainWindow::updateScheduleGradeComboBox(const QString &currentGrade)
{
    auto *comboBox = ui->student1GradeComboBox;
    comboBox->clear();
    comboBox->addItem("");
    for (const GradeStudents &group : allStudents)
    {
        if (!group.students.isEmpty()) comboBox->addItem(group.Grade);
    }
    if (comboBox->findText(currentGrade) < 0) comboBox->addItem(currentGrade);
    comboBox->setCurrentText(currentGrade);
}

// 指定学年の生徒でコンボボックスを更新する
void MainWindow::updateStudentComboBox(
    QComboBox *comboBox,
    const QString &grade,
    bool preserveMissingCurrent)
{
    const QString currentName = comboBox->currentText();

    comboBox->clear();
    comboBox->addItem("");

    for (const GradeStudents &gradeStudents : allStudents)
    {
        if (gradeStudents.Grade != grade)
        {
            continue;
        }

        for (const StudentData &student : gradeStudents.students)
        {
            comboBox->addItem(student.Name);
        }

        break;
    }

    const int index = comboBox->findText(currentName);
    if (index >= 0)
    {
        comboBox->setCurrentIndex(index);
    }
    else if (preserveMissingCurrent && !currentName.trimmed().isEmpty())
    {
        comboBox->addItem(currentName);
        comboBox->setCurrentIndex(comboBox->count() - 1);
    }
}

// 指定生徒の教科でコンボボックスを更新する
void MainWindow::updateSubjectComboBoxForStudent(
    QComboBox *comboBox,
    const QString &grade,
    const QString &studentName,
    bool preserveMissingCurrent)
{
    const QString currentSubject = comboBox->currentText();

    comboBox->clear();
    comboBox->addItem("");

    const QStringList subjectNames =
        subjectNamesForStudent(grade, studentName);

    for (const QString &subjectName : subjectNames)
    {
        const QString trimmedSubject = subjectName.trimmed();

        if (!trimmedSubject.isEmpty() &&
            comboBox->findText(trimmedSubject) < 0)
        {
            comboBox->addItem(trimmedSubject);
        }
    }

    const int index = comboBox->findText(currentSubject);
    if (index >= 0)
    {
        comboBox->setCurrentIndex(index);
    }
    else if (preserveMissingCurrent && !currentSubject.trimmed().isEmpty())
    {
        comboBox->addItem(currentSubject);
        comboBox->setCurrentIndex(comboBox->count() - 1);
    }
}

// 生徒の再読込や削除後も、旧時間割の表示を保ちながらメモの参照先を更新する。
void MainWindow::refreshScheduleStudentChoices()
{
    if (isValidCellIndex(selectedRow, selectedColumn))
    {
        const QScopedValueRollback<bool> loading(isLoadingCell, true);
        const QString grade = ui->student1GradeComboBox->currentText();
        updateScheduleGradeComboBox(grade);
        updateStudentComboBox(ui->student1ComboBox, grade, true);
        updateSubjectComboBoxForStudent(ui->student1SubjectComboBox, grade, ui->student1ComboBox->currentText(), true);
    }
    refreshLessonMemo();
}

// 登録済み講師でコンボボックスを更新する
void MainWindow::updateTeacherComboBox(QComboBox *comboBox)
{
    const QString currentName = comboBox->currentText();

    comboBox->clear();
    comboBox->addItem("");

    for (const TeacherData &teacher : teachers)
    {
        comboBox->addItem(teacher.name);
    }

    const int index = comboBox->findText(currentName);
    if (index >= 0)
    {
        comboBox->setCurrentIndex(index);
    }
    else if (!currentName.trimmed().isEmpty())
    {
        comboBox->addItem(currentName);
        comboBox->setCurrentIndex(comboBox->count() - 1);
    }

}

// 現在の時間割を対象週のファイルへ保存する
bool MainWindow::saveScheduleToFile()
{
    if (!updateCell()) return false;
    return writeScheduleToFile();
}

bool MainWindow::writeScheduleToFile()
{
    if (!currentWeek.monday.isValid())
    {
        QMessageBox::warning(
            this,
            "保存エラー",
            "保存する週が設定されていません。");
        return false;
    }

    const QString content = scheduleToJson();
    if (!writeDataFile(currentSchedulePath(), content.toUtf8())) return false;
    scheduleBaseline = content;
    pendingSentStudentCutDepth = 0;

    statusBar()->showMessage(
        currentWeek.monday.toString("yyyy年M月d日") + "の週を保存しました",
        2000);

    return true;
}

// ファイル選択画面から時間割を読み込む
void MainWindow::loadScheduleButton()
{
    if (!confirmSaveScheduleChanges("時間割の読み込み"))
    {
        return;
    }

    if (!confirmClearCellEditHistory("時間割の読み込み"))
    {
        return;
    }

    const QString fileName = QFileDialog::getOpenFileName(
        this,
        "時間割を読み込み",
        lastDialogDirectory("lastScheduleOpenDirectory", schedulesDirPath()),
        "時間割 (*.schedule)");

    if (fileName.isEmpty())
    {
        return;
    }

    if (heldScheduleInput && !confirmDiscardHeldInput("時間割を読み込み")) return;

    if (!loadScheduleFromFilePath(fileName))
    {
        return;
    }
    rememberDialogDirectory("lastScheduleOpenDirectory", fileName);

    statusBar()->showMessage(
        lastScheduleLoadCreated
            ? "読み込めない時間割をバックアップし、同じ週を新規作成しました"
        : DataIntegrity::isPathInsideDirectory(fileName, safeStorage.backupDirectory())
            ? "バックアップを読み込みました。保存すると通常の週ファイルへ復元します"
            : "時間割を読み込みました",
        4000);
}

// 前週の時間割へ切り替える
void MainWindow::showLastWeek()
{
    switchScheduleWeek(currentWeek.monday.addDays(-7));
}

// 今週の時間割へ切り替える
void MainWindow::showThisWeek()
{
    switchScheduleWeek(QDate::currentDate());
}

// 翌週の時間割へ切り替える
void MainWindow::showNextWeek()
{
    switchScheduleWeek(currentWeek.monday.addDays(7));
}

// 表示中の時間割をその翌週へコピーする
void MainWindow::copyCurrentWeekToNextWeek()
{
    if (!ensureScheduleEditable("時間割のコピーによる上書き"))
    {
        return;
    }

    if (!updateCell()) return;

    const QDate nextMonday = currentWeek.monday.addDays(7);

    if (!currentWeek.monday.isValid())
    {
        QMessageBox::warning(this, "コピーできません", "現在の週が設定されていません。");
        return;
    }

    if (currentWeek.monday == nextMonday)
    {
        statusBar()->showMessage("すでに来週の時間割です", 2000);
        return;
    }

    if (!confirmClearCellEditHistory("来週へのコピー"))
    {
        return;
    }

    const QString targetPath = scheduleFilePath(nextMonday);
    const bool targetExists = QFile::exists(targetPath);
    if (targetExists)
    {
        QByteArray targetBytes;
        if (!readDataFile(targetPath, &targetBytes)) return;
    }

    const auto answer = QMessageBox::question(
        this,
        "来週にコピー",
        QString("%1 の週の時間割を、翌週 %2 の週にコピーします。\n保存先: %3\n%4")
            .arg(currentWeek.monday.toString("yyyy年M月d日"))
            .arg(nextMonday.toString("yyyy年M月d日"))
            .arg(targetPath)
            .arg(targetExists ? "既存の時間割をバックアップして上書きします。" : "新しいファイルを作成します。"),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (answer != QMessageBox::Yes)
    {
        return;
    }

    if (!backupCurrentSchedule()) return;
    const QDate oldMonday = currentWeek.monday;
    const QString oldPath = activeSchedulePath;
    const auto oldSentStudents = currentWeek.sentStudents;
    currentWeek.monday = nextMonday;
    activeSchedulePath = targetPath;
    currentWeek.sentStudents = {};

    if (!saveScheduleToFile())
    {
        currentWeek.monday = oldMonday;
        activeSchedulePath = oldPath;
        currentWeek.sentStudents = oldSentStudents;
        return;
    }

    renderTable();
    clearCellEditHistory();

    statusBar()->showMessage("この週を来週にコピーしました", 2000);
}

// 選択した週の時間割を現在開いている週へ未保存でコピーする
void MainWindow::copySelectedWeekToCurrentWeek()
{
    if (!ensureScheduleEditable("時間割のコピーによる上書き"))
    {
        return;
    }

    if (!updateCell()) return;

    if (!currentWeek.monday.isValid())
    {
        QMessageBox::warning(this, "コピーできません", "現在の週が設定されていません。");
        return;
    }

    if (!confirmClearCellEditHistory("選んだ週のコピー"))
    {
        return;
    }

    const QString fileName = QFileDialog::getOpenFileName(
        this,
        "コピー元の時間割を選択",
        lastDialogDirectory("lastScheduleCopyDirectory", schedulesDirPath()),
        "時間割 (*.schedule)");

    if (fileName.isEmpty())
    {
        return;
    }

    rememberDialogDirectory("lastScheduleCopyDirectory", fileName);
    QByteArray sourceBytes;
    if (!readDataFile(fileName, &sourceBytes)) return;

    auto source = ScheduleWeekJson::decode(sourceBytes, MaxStudentPerTeacher);
    if (!source)
    {
        QMessageBox::warning(this, "読み込みエラー", "コピー元の時間割ファイルの形式が正しくありません。");
        return;
    }

    if (source->monday == currentWeek.monday)
    {
        statusBar()->showMessage("同じ週の時間割です", 2000);
        return;
    }

    const auto answer = QMessageBox::question(
        this,
        "この週にコピー",
        QString("%1 の週の時間割を、今開いている %2 の週にコピーします。")
            .arg(source->monday.toString("yyyy年M月d日"))
            .arg(currentWeek.monday.toString("yyyy年M月d日")),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (answer != QMessageBox::Yes)
    {
        return;
    }

    if (!backupCurrentSchedule()) return;
    source->monday = currentWeek.monday;
    source->sentStudents = {};
    currentWeek = std::move(*source);

    renderTable();
    clearCellEditHistory();

    statusBar()->showMessage("選んだ週をこの週にコピーしました（未保存）", 2000);
}

// Enterキー操作と時間割の横スクロールを処理する
bool MainWindow::eventFilter(QObject *object, QEvent *event)
{
    trackEditIdleEvent(object, event);
    if (object == ui->mainTabWidget->tabBar())
    {
        // 見出しに残ったカーソルへのホイール入力で画面が切り替わるのを防ぐ。
        if (event->type() == QEvent::Wheel)
        {
            logTabEvent("tab-bar wheel ignored");
            event->accept();
            return true;
        }
        if (tabDiagnosticsEnabled && event->type() == QEvent::MouseButtonPress)
        {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const int index = ui->mainTabWidget->tabBar()->tabAt(mouse->position().toPoint());
            if (mouse->button() == Qt::LeftButton && index >= 0)
                logTabEvent("tab-bar click " + ui->mainTabWidget->widget(index)->objectName());
        }
    }
    if (object == ui->scheduleTable->viewport() &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick))
    {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        scheduleDeselectTimer->stop();
        scheduleReclickedCell = QPersistentModelIndex();

        // Qtが選択を更新する前に、左ボタンで押したセルが選択済みか調べる。
        if (event->type() == QEvent::MouseButtonPress && mouseEvent->button() == Qt::LeftButton)
        {
            const QModelIndex index = ui->scheduleTable->indexAt(mouseEvent->position().toPoint());
            if (index.isValid() && index == ui->scheduleTable->currentIndex() &&
                ui->scheduleTable->selectionModel()->isSelected(index))
            {
                scheduleReclickedCell = index;
            }
        }
    }

    if (event->type() == QEvent::KeyPress)
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (tabDiagnosticsEnabled)
        {
            const int key = keyEvent->key();
            if (object == ui->mainTabWidget && (keyEvent->modifiers() & Qt::ControlModifier) &&
                (key == Qt::Key_Tab || key == Qt::Key_Backtab))
                logTabEvent("main-tabs keyboard control-tab");
            if (object == ui->mainTabWidget->tabBar() && (key == Qt::Key_Left || key == Qt::Key_Right))
                logTabEvent("tab-bar keyboard arrow");
        }
        const bool isEnter =
            keyEvent->key() == Qt::Key_Return ||
            keyEvent->key() == Qt::Key_Enter;

        if (isEnter)
        {
            const bool shiftPressed =
                keyEvent->modifiers().testFlag(Qt::ShiftModifier);

            if (object == ui->studentListView ||
                object == ui->studentListView->viewport())
            {
                copySelectedStudentScheduleToClipboard();
                return true;
            }

            if (object == ui->teacherListView ||
                object == ui->teacherListView->viewport())
            {
                copySelectedTeacherScheduleToClipboard();
                return true;
            }

            if (object == ui->student1MemoTextEdit ||
                object == ui->student1MemoTextEdit->viewport())
            {
                if (shiftPressed)
                {
                    return false;
                }

                updateCell();
                return true;
            }

            if (object == ui->studentMemoTextEdit ||
                object == ui->studentMemoTextEdit->viewport())
            {
                if (shiftPressed)
                {
                    return false;
                }

                saveStudent();
                return true;
            }

            if (object == ui->teacherMemoTextEdit ||
                object == ui->teacherMemoTextEdit->viewport())
            {
                if (shiftPressed)
                {
                    return false;
                }

                saveTeacher();
                return true;
            }
        }
    }

    if (object == ui->scheduleTable->viewport() &&
        event->type() == QEvent::Wheel)
    {
        auto *wheelEvent = static_cast<QWheelEvent *>(event);
        const int delta = wheelEvent->angleDelta().y();

        if (delta != 0)
        {
            QScrollBar *horizontalBar =
                ui->scheduleTable->horizontalScrollBar();

            horizontalBar->setValue(
                horizontalBar->value() - delta * scrollSpeed);

            return true;
        }
    }

    return QMainWindow::eventFilter(object, event);
}
