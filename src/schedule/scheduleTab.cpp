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

    // 半透明の選択色を元のセル背景に重ねた色を求める。
    QColor tintedScheduleBackground(const QColor &background, const QColor &selection)
    {
        constexpr qreal opacity = 0.16;
        return QColor::fromRgbF(
            background.redF() * (1 - opacity) + selection.redF() * opacity,
            background.greenF() * (1 - opacity) + selection.greenF() * opacity,
            background.blueF() * (1 - opacity) + selection.blueF() * opacity);
    }

    // 上下左右に選択セルが続く辺を除き、セルの内側に選択範囲の外周を描く。
    void drawScheduleSelectionBorder(QPainter *painter, const QRect &rect, const QModelIndex &index,
                                     const QItemSelectionModel *selection, const QColor &color)
    {
        constexpr int width = 3;
        const int row = index.row();
        const int column = index.column();
        if (!selection->isSelected(index.sibling(row, column - 1)))
            painter->fillRect(QRect(rect.left(), rect.top(), width, rect.height()), color);
        if (!selection->isSelected(index.sibling(row, column + 1)))
            painter->fillRect(QRect(rect.right() - width + 1, rect.top(), width, rect.height()), color);
        if (!selection->isSelected(index.sibling(row - 1, column)))
            painter->fillRect(QRect(rect.left(), rect.top(), rect.width(), width), color);
        if (!selection->isSelected(index.sibling(row + 1, column)))
            painter->fillRect(QRect(rect.left(), rect.bottom() - width + 1, rect.width(), width), color);
    }

    // 時間割セルの背景・文字色・罫線を描画するデリゲート
    class ScheduleCellDelegate : public QStyledItemDelegate
    {
    public:
        // 描画対象の時間割テーブルを親として受け取る
        explicit ScheduleCellDelegate(QTableWidget *parent)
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
            const auto *table = static_cast<const QTableWidget *>(parent());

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
            QColor displayTextColor = textColor;

            if (sameStudent && !overCapacity)
            {
                itemOption.backgroundBrush = QBrush(sameStudentColor);
            }
            else if (cellBackground.style() != Qt::NoBrush)
            {
                itemOption.backgroundBrush = cellBackground;
            }
            else if (oddDisplayRow)
            {
                itemOption.backgroundBrush = QBrush(
                    scheduleColorProperty(
                        table,
                        "scheduleOddRowColor",
                        QColor(244, 244, 244)));
            }

            QColor selectionColor;
            if (selected)
            {
                // Qtの選択背景と左端のマーカーを抑え、元の背景に選択色を重ねる。
                itemOption.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_MouseOver);
                selectionColor = scheduleColorProperty(table, "scheduleSelectedCellColor", QColor("#1e3a8a"));
                const QColor base = itemOption.backgroundBrush.style() == Qt::NoBrush
                    ? itemOption.palette.color(QPalette::Base)
                    : itemOption.backgroundBrush.color();
                const QColor background = tintedScheduleBackground(base, selectionColor);
                itemOption.backgroundBrush = QBrush(background);
                displayTextColor = scheduleColorProperty(table, "scheduleSelectedCellTextColor", Qt::black);
            }
            itemOption.palette.setColor(QPalette::Text, displayTextColor);

            const QWidget *widget = itemOption.widget;
            QStyle *style = widget != nullptr
                                ? widget->style()
                                : QApplication::style();
            style->drawControl(
                QStyle::CE_ItemViewItem,
                &itemOption,
                painter,
                widget);

            // 定員超過の背景と同一生徒の強調が重なる場合は、右端に同一生徒の色を残す。
            if (overCapacity && sameStudent)
            {
                constexpr int stripeWidth = 4;
                const QRect stripe(option.rect.right() - stripeWidth - 2,
                                   option.rect.top() + 2, stripeWidth,
                                   option.rect.height() - 4);
                painter->fillRect(stripe.intersected(option.rect),
                                  sameStudentColor);
            }

            drawScheduleLines(
                table,
                painter,
                option.rect,
                isDayEndColumn(table, index.column()),
                isPeriodEndRow(table, index.row()));

            if (selected)
            {
                drawScheduleSelectionBorder(painter, option.rect, index, table->selectionModel(), selectionColor);
            }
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

        // 日付と講師名の2行のうち下段を使い、列幅変更用の境界は Qt に渡す。
        int teacherAt(const QPoint &point) const
        {
            const int column = logicalIndexAt(point);
            if (column < 0 || point.y() < viewport()->height() / 2) return -1;
            const int x = point.x() - sectionViewportPosition(column);
            const int grip = style()->pixelMetric(QStyle::PM_HeaderGripMargin, nullptr, this);
            return x > grip && x < sectionSize(column) - grip ? column : -1;
        }

    protected:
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

    // 選択が変わると、選択されたままの隣接セルでも枠の有無が変わる。
    connect(ui->scheduleTable->selectionModel(), &QItemSelectionModel::selectionChanged,
            ui->scheduleTable->viewport(), qOverload<>(&QWidget::update));

    ui->scheduleTable->horizontalHeader()->setSectionsClickable(false);
    ui->scheduleTable->verticalHeader()->setSectionsClickable(false);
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

    // プログラムからの単セル移動も同じ入力確定経路を通す。
    connect(ui->scheduleTable, &QTableWidget::currentCellChanged, this,
            [this](int row, int column) { loadCell(row, column); });
    // Qt がキーボードやアクセシビリティ経由で直接更新した選択も取り込む。
    connect(ui->scheduleTable, &QTableWidget::itemSelectionChanged, this, [this]
    {
        QTimer::singleShot(0, this, [this]
        {
            auto *table = ui->scheduleTable;
            ScheduleCells cells;
            for (const auto &index : table->selectionModel()->selectedIndexes())
                cells.append({index.row(), index.column()});
            std::sort(cells.begin(), cells.end());
            if (cells != selection) changeSelection(cells, {table->currentRow(), table->currentColumn()});
        });
    });
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this]
    {
        // Windows では自分の書き込み通知が切り取り確定後に届くこともある。
        if (!QApplication::clipboard()->ownsClipboard()) pendingCut = {};
        refreshClipboard();
    });
    refreshClipboard();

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
    const bool valid = currentWeek.monday.isValid();
    const bool range = valid && !selection.isEmpty();
    const bool write = range && !scheduleEditLocked;
    bool occupied = false;
    bool printable = false;
    for (const auto &cell : std::as_const(selection))
    {
        if (!isValidCellIndex(cell.first, cell.second)) continue;
        const auto lesson = hasCell && scheduleEditorDirty && !scheduleEditLocked
            ? scheduleLessonFromEditor() : lessonAt(currentWeek, cell);
        occupied |= !lessonDataIsEmpty(lesson);
        printable |= !lesson.studentGrade.trimmed().isEmpty() && !lessonDataIsIncomplete(lesson.studentName, lesson.subject);
    }
    ui->scheduleSelectionCount->setText(QString("選択 %1 件").arg(selection.size()));
    ui->addTeacherColumnButton->setEnabled(editable);
    ui->copyToThisWeek->setEnabled(valid && !scheduleEditLocked);
    ui->copySelectedWeekToCurrentWeekButton->setEnabled(valid && !scheduleEditLocked);
    ui->removeTeacherColumnButton->setEnabled(editable);
    ui->renameTeacherColumnButton->setEnabled(editable);
    ui->actionCopyCell->setEnabled(range);
    ui->actionCutCell->setEnabled(write && occupied);
    ui->actionPasteCell->setEnabled(write && clipboardCount == selection.size());
    ui->actionClearCell->setEnabled(write && occupied);
    ui->actionSelectedCellGuidanceReport->setEnabled(range && printable);
    ui->copyCellButton->setEnabled(ui->actionCopyCell->isEnabled());
    ui->cutCellButton->setEnabled(ui->actionCutCell->isEnabled());
    ui->pasteCellButton->setEnabled(ui->actionPasteCell->isEnabled());
    ui->pasteCellButton->setToolTip(scheduleEditLocked ? "閲覧モード中は変更できません" :
        clipboardCount == 0 ? "授業データの形式・学年・生徒・教科・人数を確認してください" :
        QString("コピー元 %1 件と同じ件数を選択してください").arg(clipboardCount));
    ui->clearCellButton->setEnabled(ui->actionClearCell->isEnabled());
    ui->selectedCellGuidanceReportButton->setEnabled(range && printable);
    updateUndoRedoButtons();
}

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
    scheduleDeselectTimer->stop();
    scheduleReclickedCell = QPersistentModelIndex();
    dragStart = {-1, -1};
    const ScheduleCell cursor{ui->scheduleTable->currentRow(), ui->scheduleTable->currentColumn()};
    if (!preserveSelection)
    {
        selection.clear();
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
        for (int teacherIndex = 0; teacherIndex < std::as_const(currentWeek).columns[dayIndex].size(); ++teacherIndex)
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
                std::as_const(currentWeek).columns[dayIndex][teacherIndex].teacherName.trimmed();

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

    for (const QVector<TeacherColumn> &daySchedule : std::as_const(currentWeek.columns))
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
    ui->scheduleTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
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

    if (preserveSelection)
    {
        selectSchedule(selection, cursor, false);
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
    refreshClipboard();
    updateScheduleEditModeUi();
    renderStudentScheduleList();
}

// 各曜日へ新しい講師列を追加する
void MainWindow::addTeacherColumn()
{
    if (scheduleEditLocked || editingRange || !ensureScheduleEditable("講師の追加"))
    {
        return;
    }

    QScopedValueRollback<bool> guard(editingRange, true);
    const int oldRow = qMax(0, selectedRow);
    if (!updateCell()) return;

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

    ScheduleWeek candidate = currentWeek;
    candidate.columns[dayIndex].append(newColumn);
    const int column = firstColumnOfDay(dayIndex) + columnCountOfDay(dayIndex);
    commitSchedule(candidate, {{oldRow, column - 1}}, {{oldRow, column}}, true);
    renderTable();
    loadCell(oldRow, column);
}

void MainWindow::removeTeacherColumn()
{
    removeColumn(selectedColumn);
}

// ヘッダーからは選択と独立した列を指定する。
void MainWindow::removeColumn(int column)
{
    if (scheduleEditLocked || editingRange || !isValidCellIndex(0, column)) return;
    QScopedValueRollback<bool> guard(editingRange, true);
    if (!updateCell()) return;
    const int dayIndex = dayIndexFromColumn(column);
    const int teacherIndex = teacherIndexFromColumn(column);
    const auto removed = currentWeek.columns.at(dayIndex).at(teacherIndex);
    const auto original = ScheduleSnapshot(currentWeek);
    const auto monday = currentWeek.monday;
    const auto oldSelection = selection;
    ScheduleWeek candidate = currentWeek;
    auto &teachers = candidate.columns[dayIndex];
    teachers.removeAt(teacherIndex);
    if (teachers.isEmpty())
    {
        TeacherColumn empty;
        initializeTeacherLessons(empty);
        teachers.append(empty);
    }
    if (original.matches(candidate)) return;
    int lessonCount = 0;
    for (const auto &period : removed.lessons)
        for (const LessonData &lesson : period) if (!lessonDataIsEmpty(lesson)) ++lessonCount;
    if (QMessageBox::question(this, "講師列の削除",
            QString("%1・%2 の列と授業 %3 件を削除します。続けますか？")
                .arg(currentWeek.days.value(dayIndex), removed.teacherName).arg(lessonCount),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes ||
        scheduleEditLocked || currentWeek.monday != monday || !original.matches(currentWeek) ||
        oldSelection != selection || !backupCurrentSchedule()) return;

    const int row = qMax(0, selectedRow);
    const int next = firstColumnOfDay(dayIndex) + qMin(teacherIndex, int(teachers.size()) - 1);
    commitSchedule(candidate, {{row, column}}, {{row, next}}, true);
    renderTable();
    loadCell(row, next);
}

void MainWindow::renameTeacherColumn()
{
    renameColumn(selectedColumn, ui->teacherComboBox->currentText());
}

void MainWindow::renameColumn(int column, const QString &name)
{
    if (scheduleEditLocked || editingRange || !isValidCellIndex(0, column)) return;
    QScopedValueRollback<bool> guard(editingRange, true);
    if (!updateCell()) return;
    ScheduleWeek candidate = currentWeek;
    auto &teacher = candidate.columns[dayIndexFromColumn(column)][teacherIndexFromColumn(column)];
    if (teacher.teacherName.trimmed() == name.trimmed()) return;
    teacher.teacherName = name.trimmed();
    const int row = qMax(0, selectedRow);
    commitSchedule(candidate, {{row, column}}, {{row, column}}, true);
    renderTable();
    loadCell(row, column);
}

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
        teacherIndex < 0 || teacherIndex >= std::as_const(currentWeek).columns[dayIndex].size() ||
        periodIndex < 0 || periodIndex >= currentWeek.periods.size() ||
        studentIndex < 0 || studentIndex >= MaxStudentPerTeacher)
    {
        return false;
    }

    if (periodIndex >= std::as_const(currentWeek).columns[dayIndex][teacherIndex].lessons.size() ||
        studentIndex >= std::as_const(currentWeek).columns[dayIndex][teacherIndex].lessons[periodIndex].size())
    {
        return false;
    }

    return true;
}

// 直前の編集を反映して指定セルを編集欄へ読み込む
void MainWindow::loadCell(int row, int column)
{
    if (switchingScheduleCell) return;
    const bool valid = isValidCellIndex(row, column);
    changeSelection(valid ? ScheduleCells{{row, column}} : ScheduleCells{}, {row, column});
}

// 選択復元時には以前の入力を再度確定しない。
void MainWindow::loadScheduleEditor()
{
    const bool hasCell = isValidCellIndex(selectedRow, selectedColumn);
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
        const auto &lesson = selectedScheduleLesson();
        if (!lesson.studentGrade.trimmed().isEmpty() && !lesson.studentName.trimmed().isEmpty())
        {
            int column = 0;
            for (const auto &day : std::as_const(currentWeek.columns))
            {
                for (const auto &teacher : day)
                {
                    int row = 0;
                    for (const auto &period : teacher.lessons)
                    {
                        for (const auto &other : period)
                        {
                            if (lesson.studentName == other.studentName && lesson.studentGrade == other.studentGrade &&
                                (row != selectedRow || column != selectedColumn)) cells.insert({row, column});
                            ++row;
                        }
                    }
                    ++column;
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
    return std::as_const(currentWeek).columns[dayIndexFromColumn(selectedColumn)][teacherIndexFromColumn(selectedColumn)]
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
    if (before == after)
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
    renderStudentScheduleList();
    updateScheduleCellActions();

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
            std::as_const(currentWeek).columns[dayIndex][teacherIndex].lessons[periodIndex][studentIndex];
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

// 単一選択の授業を入力欄に表示する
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

    const TeacherColumn &teacher = std::as_const(currentWeek).columns[dayIndex][teacherIndex];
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

// 時間割の学年候補を更新する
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
    pendingCut = {};

    statusBar()->showMessage(
        currentWeek.monday.toString("yyyy年M月d日") + "の週を保存しました",
        2000);

    return true;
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
    if (editingRange || !ensureScheduleEditable("時間割のコピーによる上書き"))
    {
        return;
    }

    if (!updateCell()) return;

    QScopedValueRollback<bool> guard(editingRange, true);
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

    const auto original = ScheduleSnapshot(currentWeek);
    const auto originalPath = currentSchedulePath();
    const QString targetPath = scheduleFilePath(nextMonday);
    const bool targetExists = QFile::exists(targetPath);
    if (targetExists)
    {
        QByteArray targetBytes;
        if (QFileInfo(targetPath) == QFileInfo(currentSchedulePath()) ||
            !readDataFile(targetPath, &targetBytes, false)) return;
        const auto target = ScheduleWeekJson::decode(targetBytes, MaxStudentPerTeacher);
        if (!target || target->monday != nextMonday)
        {
            QMessageBox::warning(this, "コピーできません", "翌週ファイルの週または枠数が一致しません。");
            return;
        }
        safeStorage.acceptRead(targetPath, targetBytes);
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

    if (scheduleEditLocked || currentWeek.monday.addDays(7) != nextMonday ||
        originalPath != currentSchedulePath() || !original.matches(currentWeek) || !backupCurrentSchedule()) return;
    ScheduleWeek candidate = currentWeek;
    candidate.monday = nextMonday;
    candidate.sentStudents = {};
    if (!writeDataFile(targetPath, ScheduleWeekJson::encode(candidate), !targetExists)) return;
    applyLoadedSchedule(std::move(candidate), targetPath);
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
    copyScheduleFrom(fileName);
}

void MainWindow::copyScheduleFrom(const QString &fileName)
{
    if (editingRange || scheduleEditLocked || QFileInfo(fileName) == QFileInfo(currentSchedulePath())) return;
    QScopedValueRollback<bool> guard(editingRange, true);
    QByteArray sourceBytes;
    if (!readDataFile(fileName, &sourceBytes, false)) return;

    auto source = ScheduleWeekJson::decode(sourceBytes, MaxStudentPerTeacher);
    if (!source)
    {
        QMessageBox::warning(this, "読み込みエラー", "コピー元の時間割ファイルの形式が正しくありません。");
        return;
    }

    if (source->monday == currentWeek.monday ||
        ScheduleSnapshot(*source).matches(currentWeek))
    {
        statusBar()->showMessage("同じ週または同じ内容のため変更しませんでした", 2000);
        return;
    }

    const auto original = ScheduleSnapshot(currentWeek);
    const auto monday = currentWeek.monday;
    const auto path = currentSchedulePath();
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

    if (scheduleEditLocked || currentWeek.monday != monday || path != currentSchedulePath() ||
        !original.matches(currentWeek) || !backupCurrentSchedule()) return;
    const ScheduleCells origin = selection.isEmpty() ? ScheduleCells{{0, 0}} : selection;
    int columns = 0;
    for (const auto &day : std::as_const(source->columns)) columns += day.size();
    const int row = qMin(origin.first().first, int(source->periods.size()) * MaxStudentPerTeacher - 1);
    const int column = qMin(origin.first().second, columns - 1);
    commitSchedule(*source, origin, {{row, column}}, true, true);
    renderTable();
    loadCell(row, column);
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
    if (scheduleDeselectTimer && (event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::MouseButtonDblClick) &&
        object == ui->scheduleTable->horizontalHeader()->viewport())
    {
        scheduleDeselectTimer->stop();
        const auto *mouse = static_cast<QMouseEvent *>(event);
        auto *header = static_cast<ScheduleHeaderView *>(ui->scheduleTable->horizontalHeader());
        const int column = header->teacherAt(mouse->position().toPoint());
        if (column >= 0 && isValidCellIndex(0, column))
        {
            if (mouse->button() == Qt::RightButton && event->type() == QEvent::MouseButtonPress)
            {
                showTeacherMenu(column, mouse->globalPosition().toPoint());
                return true;
            }
            if (mouse->button() == Qt::LeftButton && event->type() == QEvent::MouseButtonDblClick &&
                !mouse->modifiers())
            {
                printTeacherColumn(column, false);
                return true;
            }
        }
    }
    if (scheduleDeselectTimer && scheduleInput(object, event)) return true;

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
