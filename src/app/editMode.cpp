#include "mainwindow.h"
#include "editidle.h"
#include "editpassword.h"
#include "ui_mainwindow.h"

#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QInputMethodEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QWindow>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace
{
    qint64 idleClock()
    {
#ifdef Q_OS_WIN
        // Windowsの起動からの経過時間にはスリープ・休止時間も含まれる。
        return static_cast<qint64>(GetTickCount64());
#else
        static const QElapsedTimer clock = [] { QElapsedTimer timer; timer.start(); return timer; }();
        return clock.elapsed();
#endif
    }
}

// ウィンドウ配下の入力を、タブやダイアログをまたいで監視する。
void MainWindow::setupEditIdle()
{
    editIdleTimer = new QTimer(this);
    editIdleTimer->setInterval(500);
    connect(editIdleTimer, &QTimer::timeout, this, [this]() { checkEditIdle(idleClock()); });
    qApp->installEventFilter(this);
    resetEditIdleTimer();
}

// 編集モードに入った時点、設定変更時、明示的な入力時から計り直す。
void MainWindow::resetEditIdleTimer()
{
    if (scheduleEditLocked || !EditIdle::enabled(localSettings))
    {
        editIdleTimer->stop();
        return;
    }

    editIdleLastActivity = idleClock();
    if (!editIdleTimer->isActive()) editIdleTimer->start();
}

void MainWindow::trackEditIdleEvent(QObject *object, QEvent *event)
{
    if (scheduleEditLocked || changingEditMode) return;

    // 自アプリのウィンドウに届いた操作だけを対象にする。
    QObject *owner = object;
    while (owner && owner != this) owner = owner->parent();
    if (!owner && object != windowHandle()) return;

    switch (event->type())
    {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::NonClientAreaMouseButtonPress:
    case QEvent::NonClientAreaMouseButtonDblClick:
        editIdlePressedButtons |= static_cast<QMouseEvent *>(event)->button();
        resetEditIdleTimer();
        break;
    case QEvent::MouseButtonRelease:
    case QEvent::NonClientAreaMouseButtonRelease:
        editIdlePressedButtons &= ~static_cast<QMouseEvent *>(event)->button();
        break;
    case QEvent::UngrabMouse:
        editIdlePressedButtons = Qt::NoButton;
        break;
    case QEvent::MouseMove:
    case QEvent::NonClientAreaMouseMove:
        editIdlePressedButtons &= static_cast<QMouseEvent *>(event)->buttons();
        if (editIdlePressedButtons) resetEditIdleTimer();
        break;
    case QEvent::FocusOut:
        if (object == editIdleImeEditor &&
            static_cast<QFocusEvent *>(event)->reason() != Qt::ActiveWindowFocusReason)
            editIdleImeEditor.clear();
        break;
    case QEvent::InputMethod:
    {
        const auto *input = static_cast<QInputMethodEvent *>(event);
        editIdleImeEditor = input->preeditString().isEmpty() ? nullptr : object;
        if (!input->preeditString().isEmpty() || !input->commitString().isEmpty()) resetEditIdleTimer();
        break;
    }
    case QEvent::KeyPress:
    case QEvent::Shortcut:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TabletPress:
    case QEvent::DragMove:
    case QEvent::Drop:
        resetEditIdleTimer();
        break;
    default:
        break;
    }
}

// 待機中の操作が終わるまで、経過時間を保ったまま再評価する。
void MainWindow::checkEditIdle(qint64 now)
{
    if (!editIdleTimer->isActive() || scheduleEditLocked || changingEditMode ||
        now - editIdleLastActivity < EditIdle::minutes(localSettings) * 60'000LL)
        return;

#ifdef Q_OS_WIN
    // ウィンドウ外でマウスを離した場合は、Qtのボタン状態が残っていても解除できる。
    if (QApplication::applicationState() != Qt::ApplicationActive && editIdlePressedButtons &&
        !(GetAsyncKeyState(VK_LBUTTON) & 0x8000) && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000) &&
        !(GetAsyncKeyState(VK_MBUTTON) & 0x8000) && !(GetAsyncKeyState(VK_XBUTTON1) & 0x8000) &&
        !(GetAsyncKeyState(VK_XBUTTON2) & 0x8000))
        editIdlePressedButtons = Qt::NoButton;
#endif
    if (editIdlePressedButtons || editIdleImeEditor || QWidget::mouseGrabber() ||
        QApplication::activeModalWidget() || QApplication::activePopupWidget() ||
        QThread::currentThread()->loopLevel() > 1)
        return;

    enterViewMode();
}

// 閲覧モードに入る側だけが自動保存を行う。
void MainWindow::toggleScheduleEditMode()
{
    if (scheduleEditLocked) requestEditMode();
    else enterViewMode();
}

bool MainWindow::enterViewMode()
{
    if (scheduleEditLocked || changingEditMode) return false;
    const QScopedValueRollback<bool> switching(changingEditMode, true);
    editIdleTimer->stop();
    // エラーのダイアログを閉じた後も、次の操作があるまで再試行しない。

    if (!saveLessonMemo()) return false;

    // 生徒の保存前に、未反映の授業が参照していた登録情報を覚えておく。
    const LessonData cellInput = scheduleLessonFromEditor();
    const bool checkCell = scheduleEditorDirty && isValidCellIndex(selectedRow, selectedColumn);
    const bool newReference = checkCell && [&]()
    {
        const LessonData &before = selectedScheduleLesson();
        return cellInput.studentGrade != before.studentGrade ||
               cellInput.studentName != before.studentName || cellInput.subject != before.subject;
    }();
    const bool hasStudent = newReference && findStudentData(cellInput.studentGrade, cellInput.studentName, nullptr);
    const bool hasSubject = newReference && studentSubjectFor(cellInput.studentGrade, cellInput.studentName, cellInput.subject);

    const auto studentAction = EditorSave::actionFor(saveStudentFromEditor(true));
    if (studentAction == EditorSave::Action::Abort) return false;

    // 後続の保存が失敗しても、今回失われた参照を再試行時に登録しない。
    invalidatedScheduleDraft = invalidatedScheduleDraft ||
        (hasStudent && !findStudentData(cellInput.studentGrade, cellInput.studentName, nullptr)) ||
        (hasSubject && !studentSubjectFor(cellInput.studentGrade, cellInput.studentName, cellInput.subject));

    const auto teacherAction = EditorSave::actionFor(saveTeacherFromEditorForRow(loadedTeacherListRow, true));
    if (teacherAction == EditorSave::Action::Abort) return false;

    const auto cellAction = EditorSave::actionFor(applyScheduleEditor(true));
    if (cellAction == EditorSave::Action::Abort) return false;

    if (currentWeek.monday.isValid() && scheduleToJson() != scheduleBaseline && !writeScheduleToFile()) return false;

    heldScheduleInput = cellAction == EditorSave::Action::HoldDraft;
    heldTeacherInput = teacherAction == EditorSave::Action::HoldDraft;
    if (studentAction == EditorSave::Action::HoldDraft) holdStudentInput();

    scheduleEditLocked = true;
    editIdlePressedButtons = Qt::NoButton;
    editIdleImeEditor.clear();
    if (heldScheduleInput) refreshLessonMemo();
    updateEditModeUi();
    const bool held = heldScheduleInput || heldStudentInput || heldTeacherInput;
    statusBar()->showMessage(held ? "閲覧モードに切り替えました。未反映の入力内容が残っています"
                                 : "閲覧モードに切り替えました", held ? 5000 : 2000);
    return true;
}

// 編集モードへの確認・認証が済んでから、保持した入力を編集欄に戻す。
void MainWindow::requestEditMode()
{
    if (!scheduleEditLocked || changingEditMode) return;
    const QScopedValueRollback<bool> switching(changingEditMode, true);
    if (scheduleEditConfirmOnUnlock == EditPassword::Confirmation &&
        QMessageBox::question(this, "編集モードへの切り替え",
            "変更や給与明細の出力ができる編集モードに切り替えますか？",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;

    if (scheduleEditConfirmOnUnlock == EditPassword::Password &&
        !EditPassword::authenticate(this, scheduleEditPassword))
        return;

    if (heldScheduleInput && !saveLessonMemo()) return;
    if (!resumeStudentInput()) return;

    scheduleEditLocked = false;
    heldTeacherInput = false;
    if (heldScheduleInput)
    {
        heldScheduleInput = false;
        refreshLessonMemo();
    }
    updateEditModeUi();
    resetEditIdleTimer();
    statusBar()->showMessage("編集モードに切り替えました", 2000);
}

// 閲覧中の未反映入力は、失われる操作でのみ破棄を確認する。
bool MainWindow::confirmDiscardHeldInput(const QString &operation)
{
    QMessageBox dialog(QMessageBox::Question, "未反映の入力",
        QString("未反映の入力内容が残っています。\n入力内容を破棄して%1ますか？").arg(operation),
        QMessageBox::Discard | QMessageBox::Cancel, this);
    dialog.button(QMessageBox::Discard)->setText("破棄する");
    dialog.button(QMessageBox::Cancel)->setText("キャンセル");
    dialog.setDefaultButton(QMessageBox::Cancel);
    return dialog.exec() == QMessageBox::Discard;
}
