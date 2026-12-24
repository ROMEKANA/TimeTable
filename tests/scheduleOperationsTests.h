#pragma once

#include "../src/schedule/scheduleWeekJson.h"
#include <QElapsedTimer>
#include <QLockFile>
#include <QMimeData>
#include <QHeaderView>
#include <QMenu>
#include <QPrintPreviewDialog>
#include <QScrollBar>
#ifdef Q_OS_WIN
#include <windows.h>
#include <psapi.h>
#endif

// lessonMemoTests の隔離プロセスと合成データだけを使う。
struct ScheduleOperationsTest
{
    static void exercise(MainWindow &w, const QString &path, const QString &next)
    {
        auto &table = widget<QTableWidget>(w, "scheduleTable");
        check(w.scheduleEditLocked && !widget<QAction>(w, "actionCutCell").isEnabled(), "locked range");
        w.requestEditMode();
        const auto initial = w.scheduleToJson();
        testSelectionAppearance(w, table);
        testSelectionAndReports(w, table);
        testClipboard(w);
        check(w.scheduleToJson() == initial, "navigation and output leave week unchanged");
        auto &week = w.currentWeek;
        w.loadCell(0, 1);
        w.clearCell();
        w.addTeacherColumn();
        answerDialog(QMessageBox::No);
        w.removeColumn(0);
        check(w.historyIndex == 2, "cancel delete");
        const auto storage = w.safeStorage;
        const auto beforeDelete = w.scheduleToJson();
        w.safeStorage = SafeStorage(path);
        // 実在するファイルの下には退避先を作成できない。
        QTimer::singleShot(0, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            check(box && box->button(QMessageBox::Yes), "delete confirmation");
            box->button(QMessageBox::Yes)->click();
            answerDialog(QMessageBox::Ok);
        });
        w.removeColumn(0);
        check(w.scheduleToJson() == beforeDelete && w.historyIndex == 2, "failed backup cancels deletion");
        w.safeStorage = storage;
        answerDialog(QMessageBox::Yes);
        w.removeColumn(0);
        w.renameColumn(0, "Renamed");
        w.renameColumn(0, " Renamed ");
        check(w.historyIndex == 4 && w.writeScheduleToFile(), "structural edits");
        const auto saved = w.scheduleBaseline;
        check(w.enterViewMode(), "view mode");
        w.requestEditMode();
        for (int i = 0; i < 4; ++i) w.undoCellEdit();
        check(w.scheduleToJson() == initial && w.selectedColumn == 1 && w.scheduleBaseline == saved, "undo all");
        for (int i = 0; i < 4; ++i) w.redoCellEdit();
        check(w.scheduleToJson() == saved, "redo all");
        for (int i = 0; i < 4; ++i) w.undoCellEdit();

        auto click = [&](int row, int column, Qt::KeyboardModifiers mods)
        {
            const QPoint point = table.visualRect(table.model()->index(row, column)).center();
            QMouseEvent event(QEvent::MouseButtonPress, point, table.viewport()->mapToGlobal(point),
                              Qt::LeftButton, Qt::LeftButton, mods);
            QApplication::sendEvent(table.viewport(), &event);
        };
        click(0, 0, Qt::NoModifier);
        click(1, 1, Qt::ShiftModifier);
        check(w.selection.size() == 4 && w.selectedRow < 0, "rectangle");
        click(1, 0, Qt::ControlModifier);
        check(w.selection.size() == 3, "toggle");
        click(1, 0, Qt::ControlModifier);
        w.copyCell();
        w.changeSelection({{1, 3}, {0, 3}, {1, 2}, {0, 2}}, {1, 3});
        w.pasteCell();
        check(w.historyIndex == 1 && w.history.size() == 2 && w.lessonAt(week,{0,3}).studentName == "B", "batch branch");
        w.undoCellEdit();
        check(w.scheduleToJson() == initial && w.selection.size() == 4, "batch undo");
        week.sentStudents.add("中1", "A");
        week.sentStudents.add("中1", "B");
        w.changeSelection({{0, 0}, {0, 1}}, {0, 1});
        w.cutCell();
        check(week.sentStudents.students().isEmpty(), "cut clears");
        w.changeSelection({{1, 0}, {1, 1}}, {1, 0});
        w.pasteCell();
        check(week.sentStudents.students().isEmpty(), "same columns do not restore");
        w.undoCellEdit();
        w.undoCellEdit();
        w.loadCell(1, 1);
        QApplication::clipboard()->setText(QString::fromUtf8(ScheduleWeekJson::encodeLesson({"A", "中1", "数学", 1})));
        w.pasteCell();
        check(w.historyIndex == 0 && w.scheduleToJson() == initial, "capacity failure keeps redo");
        auto *broken = new QMimeData;
        broken->setText(QString::fromUtf8(ScheduleWeekJson::encodeLesson({"B", "中1", "数学", 0})));
        broken->setData("application/x-timetable-lessons+json", "{");
        QApplication::clipboard()->setMimeData(broken);
        w.pasteCell();
        check(w.scheduleToJson() == initial, "no fallback on corrupt mime");

        const auto external = oldSchedule("2026-09-14");
        put(path, external);
        w.copyScheduleFrom(path);
        answerDialog(QMessageBox::Ok);
        check(!w.writeScheduleToFile() && read(path) == external, "copy source preserves conflict");
        QLockFile lock(next + ".lock");
        check(lock.tryLock(), "next week lock");
        QTimer::singleShot(0, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            check(box && box->button(QMessageBox::Yes), "next week confirmation");
            box->button(QMessageBox::Yes)->click();
            answerDialog(QMessageBox::Ok);
        });
        w.copyCurrentWeekToNextWeek();
        check(w.currentSchedulePath() == path && w.scheduleToJson() == initial && w.historyIndex == 0 &&
              w.scheduleBaseline == saved && read(next) == external, "failed copy is atomic");
        lock.unlock();
        const auto changed = external + " ";
        QTimer::singleShot(0, [=] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            check(box && box->button(QMessageBox::Yes), "overwrite confirmation");
            put(next, changed);
            box->button(QMessageBox::Yes)->click();
            answerDialog(QMessageBox::Ok);
        });
        w.copyCurrentWeekToNextWeek();
        check(read(next) == changed && w.scheduleToJson() == initial && w.currentSchedulePath() == path &&
              w.scheduleBaseline == saved && w.historyIndex == 0, "race after overwrite confirmation");

        // 読み込み時の週の検証が失敗しても、外部版の保存を承認したことにはならない。
        answerDialog(QMessageBox::Ok);
        check(!w.loadScheduleFromFile(week.monday), "reject wrong week");
        answerDialog(QMessageBox::Ok);
        check(!w.writeScheduleToFile() && read(path) == external, "wrong week did not advance baseline");
        w.renameColumn(0, "Different");
        answerDialog(QMessageBox::Yes);
        w.copyScheduleFrom(next);
        check(w.currentSchedulePath() == path && w.scheduleToJson() == initial, "copy to current week");
        w.undoCellEdit();
        check(week.columns.at(0).at(0).teacherName == "Different", "undo replacement");
        w.redoCellEdit();
        w.loadCell(0, 0);
        w.copyCell();
        check(w.loadScheduleFromFilePath(next) && w.history.isEmpty(), "load resets history");
        w.loadCell(1, 0);
        w.pasteCell();
        check(w.selectedScheduleLesson().studentName == "A", "clipboard across weeks");
    }

    // 実際のビューポートを画像に描き、選択の外周と背景を確認する。
    static void testSelectionAppearance(MainWindow &w, QTableWidget &table)
    {
        const auto selectionColor = w.scheduleSelectedCellColor;
        const auto selectionTextColor = w.scheduleSelectedCellTextColor;
        const auto rect = [&](int row, int column) { return table.visualRect(table.model()->index(row, column)); };
        const auto render = [&]
        {
            QApplication::processEvents();
            QImage image(table.viewport()->size(), QImage::Format_RGB32);
            table.viewport()->render(&image);
            return image;
        };
        const auto hasInk = [](const QImage &image, const QRect &area, const QColor &color)
        {
            const QRect visible = area.intersected(image.rect());
            for (int y = visible.top(); y <= visible.bottom(); ++y)
                for (int x = visible.left(); x <= visible.right(); ++x)
                {
                    const QColor pixel = image.pixelColor(x, y);
                    if (qAbs(pixel.red() - color.red()) < 16 && qAbs(pixel.green() - color.green()) < 16 &&
                        qAbs(pixel.blue() - color.blue()) < 16) return true;
                }
            return false;
        };

        w.loadCell(-1, -1);
        const auto baseline = render();
        const QRect first = rect(0, 0);
        const QRect next = rect(0, 1);
        const QRect below = rect(1, 0);
        const QPoint middle = first.center();
        const QPoint top(middle.x(), first.top());
        const QPoint left(first.left(), middle.y());
        const QPoint right(first.right(), middle.y());
        const QPoint bottom(middle.x(), first.bottom());
        const QRect textArea(first.left() + 3, first.top() + 3, 60, 40);
        const QColor border(selectionColor);
        w.loadCell(0, 0);
        auto image = render();
        check(image.pixelColor(top) == border && image.pixelColor(left) == border &&
              image.pixelColor(right) == border && image.pixelColor(bottom) == border &&
              image.pixelColor(top + QPoint(0, 2)) == border && image.pixelColor(top + QPoint(0, 3)) != border,
              "single selection has four three-pixel edges");
        const auto tint = image.pixelColor(middle);
        check(tint != baseline.pixelColor(middle) && tint != border &&
              hasInk(image, textArea, QColor(Qt::black)), "light tint keeps the text legible");
        check(image.pixelColor(rect(0, 2).center()) == QColor(w.scheduleSameStudentCellColor),
              "same student is still highlighted");

        w.changeSelection({{0, 0}, {0, 1}, {1, 0}, {1, 1}}, {1, 1});
        image = render();
        check(image.pixelColor(top) == border && image.pixelColor(left) == border &&
              image.pixelColor(QPoint(next.right(), next.center().y())) == border &&
              image.pixelColor(QPoint(below.center().x(), below.bottom())) == border &&
              image.pixelColor(right) == baseline.pixelColor(right) &&
              image.pixelColor(bottom) == baseline.pixelColor(bottom), "rectangle keeps grid lines inside its frame");

        w.changeSelection({{0, 0}, {1, 1}}, {1, 1});
        image = render();
        check(image.pixelColor(right) == border && image.pixelColor(bottom) == border &&
              image.pixelColor(rect(1, 1).topLeft()) == border &&
              image.pixelColor(next.center()) == baseline.pixelColor(next.center()), "disconnected selection restores exposed edges");

        const QColor changedBorder("#006b47");
        const QColor changedText("#004020");
        w.scheduleSelectedCellColor = changedBorder.name();
        w.scheduleSelectedCellTextColor = changedText.name();
        // 先頭の授業の定員を1人にして、その下の枠を定員超過として表示する。
        const auto priorLimit = w.mutableLesson(w.currentWeek, {0, 0}).maxStudents;
        w.mutableLesson(w.currentWeek, {0, 0}).maxStudents = 1;
        w.changeSelection({{0, 0}, {0, 1}, {1, 0}}, {0, 0});
        w.renderTable(true);
        image = render();
        const QColor capacityTint = image.pixelColor(rect(1, 0).center());
        check(image.pixelColor(top) == changedBorder && image.pixelColor(middle) != tint &&
              hasInk(image, textArea, changedText), "updated colors reach the frame, tint and text");
        check(capacityTint.red() > capacityTint.green() + 70 &&
              image.pixelColor(rect(1, 0).bottomLeft()) == changedBorder &&
              image.pixelColor(QPoint(rect(1, 0).right(), rect(1, 0).center().y())) == changedBorder,
              "capacity color stays visible inside an irregular selection");

        const auto scrollMode = table.horizontalScrollMode();
        const int lastWidth = table.columnWidth(3);
        table.setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        table.setColumnWidth(3, table.viewport()->width());
        QApplication::processEvents();
        table.horizontalScrollBar()->setValue(8);
        image = render();
        check(rect(0, 0).left() == -8, "scroll fixture moves the first cell");
        check(image.pixelColor(QPoint(0, top.y())) == changedBorder &&
              image.pixelColor(QPoint(0, rect(0, 0).center().y())) != changedBorder &&
              image.pixelColor(QPoint(rect(0, 1).right(), next.center().y())) == changedBorder,
              "scroll clips the selection at the viewport edge");
        table.horizontalScrollBar()->setValue(0);
        table.setColumnWidth(3, lastWidth);
        table.setHorizontalScrollMode(scrollMode);

        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(&table, &escape);
        image = render();
        check(image.pixelColor(top) == baseline.pixelColor(top) &&
              image.pixelColor(middle) == baseline.pixelColor(middle) &&
              image.pixelColor(rect(1, 0).center()) == QColor(w.scheduleOverCapacityCellColor),
              "clear selection restores original colors");
        w.mutableLesson(w.currentWeek, {0, 0}).maxStudents = priorLimit;
        w.scheduleSelectedCellColor = selectionColor;
        w.scheduleSelectedCellTextColor = selectionTextColor;
        w.renderTable(true);
    }

    static void testClipboard(MainWindow &w)
    {
        auto &week = w.currentWeek;
        const auto saved = w.scheduleToJson();
        const auto mime = "application/x-timetable-lessons+json";
        auto *clipboard = QApplication::clipboard();
        w.changeSelection({{1, 0}, {0, 0}}, {1, 0});
        w.copyCell();
        w.changeSelection({{0, 3}, {0, 1}}, {0, 1});
        w.pasteCell();
        check(w.lessonAt(week, {0, 1}).studentName == "A" && lessonDataIsEmpty(w.lessonAt(week, {0, 3})),
              "vertical pair to non-contiguous row with blank overwrite");
        w.undoCellEdit();
        w.clearCellEditHistory();
        const ScheduleCells source{{0, 0}, {0, 1}};
        w.changeSelection(source, source.first());
        w.copyCell();
        const auto original = clipboard->mimeData()->data(mime);
        auto root = QJsonDocument::fromJson(original).object();
        auto array = root.value("cells").toArray();
        check(array.size() == 2 && !array.at(0).toObject().contains("memo"), "no private memo");
        auto malformed = array.last().toObject();
        malformed["maxStudents"] = "2";
        array[1] = malformed;
        root["cells"] = array;
        clipboard->setText(QString::fromUtf8(QJsonDocument(root).toJson()));
        w.pasteCell();
        check(w.clipboardCount == 0 && w.history.isEmpty() && w.scheduleToJson() == saved, "bad final lesson");
        root["version"] = 2;
        root["cells"] = QJsonDocument::fromJson(original).object().value("cells");
        clipboard->setText(QString::fromUtf8(QJsonDocument(root).toJson()));
        check(w.clipboardCount == 0, "unknown version");
        clipboard->setText(R"({"student1Grade":"中1","student1Name":"B","student1Subject":"数学"})");
        w.pasteCell();
        check(w.clipboardCount == 1 && w.history.isEmpty(), "legacy count mismatch");
        w.loadCell(1, 1);
        w.pasteCell();
        check(w.selectedScheduleLesson().studentName == "B", "legacy single lesson");
        w.undoCellEdit();
        w.clearCellEditHistory();

        // 後段の形式エラーでは授業の入力も履歴に残さない。
        w.loadCell(0, 0);
        widget<QComboBox>(w, "student1SubjectComboBox").setCurrentText("数学");
        clipboard->setText("invalid");
        w.pasteCell();
        check(w.scheduleEditorDirty && w.history.isEmpty() && w.scheduleToJson() == saved, "draft held on refusal");
        clipboard->setText(R"({"studentGrade":"中1","studentName":"B","subject":"数学"})");
        w.pasteCell();
        check(w.historyIndex == 2, "draft and paste are independent");
        w.undoCellEdit();
        check(w.selectedScheduleLesson().subject == "数学" && w.selectedScheduleLesson().studentName == "A", "restore draft");
        w.undoCellEdit();
        w.clearCellEditHistory();

        // 行優先の2人分を別列へ移す。真ん中の列を両方の範囲で使う。
        w.addTeacherColumn();
        week.sentStudents.add("中1", "A");
        week.sentStudents.add("中1", "B");
        w.changeSelection(source, source.first());
        w.cutCell();
        w.loadCell(1, 1);
        w.pasteCell();
        check(w.historyIndex == 2 && !w.pendingCut.token.isEmpty(), "cut retry after count mismatch");
        w.changeSelection({{1, 1}, {1, 2}}, {1, 1});
        w.pasteCell();
        check(week.sentStudents.students().size() == 2, "two same-time recipients restored");
        w.undoCellEdit();
        w.undoCellEdit();
        w.undoCellEdit();
        check(w.scheduleToJson() == saved, "undo does not recreate marks");
        w.clearCellEditHistory();

        w.loadCell(0, 0);
        week.sentStudents.add("中1", "A");
        w.cutCell();
        const auto cutData = clipboard->mimeData()->data(mime);
        w.undoCellEdit();
        w.clearCell();
        auto *old = new QMimeData();
        old->setData(mime, cutData);
        clipboard->setMimeData(old);
        w.loadCell(1, 1);
        w.pasteCell();
        check(!week.sentStudents.contains("中1", "A"), "stale token at reused depth");
        w.undoCellEdit();
        w.undoCellEdit();
        w.clearCellEditHistory();

        // 最終位置の定員違反で前のセルも書き換えない。
        w.changeSelection({{0, 2}, {1, 3}}, {0, 2});
        root = QJsonDocument::fromJson(original).object();
        array = root["cells"].toArray();
        auto last = array.last().toObject();
        last["maxStudents"] = 1;
        array[1] = last;
        array[0] = last;
        root["cells"] = array;
        clipboard->setText(QString::fromUtf8(QJsonDocument(root).toJson()));
        w.pasteCell();
        check(w.history.isEmpty() && w.scheduleToJson() == saved, "last overflow rolls back range");
    }

    static void testSelectionAndReports(MainWindow &w, QTableWidget &table)
    {
        QTimer unexpectedDialog;
        QObject::connect(&unexpectedDialog, &QTimer::timeout, [] {
            if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                check(false, qPrintable(dialog->windowTitle() + " " + dialog->text()));
        });
        unexpectedDialog.start(1000);
        const auto key = [&](int code, Qt::KeyboardModifiers mods = Qt::NoModifier)
        {
            QKeyEvent event(QEvent::KeyPress, code, mods);
            QApplication::sendEvent(&table, &event);
        };
        const auto mouse = [&](QWidget *view, QPoint point, QEvent::Type type, Qt::MouseButton button)
        {
            QMouseEvent event(type, point, view->mapToGlobal(point), button,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton :
                              type == QEvent::MouseMove ? Qt::LeftButton : button, Qt::NoModifier);
            QApplication::sendEvent(view, &event);
        };
        auto point = [&](int r, int c) { return table.visualRect(table.model()->index(r, c)).center(); };
        mouse(table.viewport(), point(0, 0), QEvent::MouseButtonPress, Qt::LeftButton);
        mouse(table.viewport(), point(1, 2), QEvent::MouseMove, Qt::NoButton);
        mouse(table.viewport(), point(1, 2), QEvent::MouseButtonRelease, Qt::LeftButton);
        check(w.selection.size() == 6 && !w.scheduleDeselectTimer->isActive(), "drag across days");
        key(Qt::Key_Left, Qt::ShiftModifier);
        check(w.selection.size() == 4, "shift arrow");
        key(Qt::Key_Escape);
        check(w.selection.isEmpty() && table.selectionModel()->selectedIndexes().isEmpty(), "escape");
        check(!widget<QPushButton>(w, "selectedCellGuidanceReportButton").isEnabled(),
              "no report without a selection");
        w.loadCell(0, 0);
        mouse(table.viewport(), point(0, 0), QEvent::MouseButtonPress, Qt::LeftButton);
        mouse(table.viewport(), point(0, 0), QEvent::MouseButtonRelease, Qt::LeftButton);
        check(w.scheduleDeselectTimer->isActive(), "repeat timer");
        const auto inspectMenu = [](bool header, bool single)
        {
            QTimer::singleShot(0, [=]
            {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                check(menu, "popup");
                QStringList labels;
                for (auto *action : menu->actions()) labels.append(action->text());
                const QStringList expected = header
                    ? QStringList{"講師名の変更", "講師列を削除", "", "講師用予定表を印刷", "印刷をプレビュー", "", "講師情報を表示"}
                    : QStringList{"切り取り", "コピー", "貼り付け", "消去", "元に戻す", "やり直す",
                                  "指導報告書を印刷", "印刷をプレビュー", "生徒情報を表示"};
                check(labels == expected && menu->actions().last()->isEnabled() == single, "menu order and person");
                menu->close();
            });
        };
        inspectMenu(false, true);
        mouse(table.viewport(), point(0, 1), QEvent::MouseButtonPress, Qt::RightButton);
        check(w.selectedColumn == 1 && !w.scheduleDeselectTimer->isActive(), "right click outside");
        const ScheduleCells cells{{0, 0}, {0, 1}, {0, 2}, {1, 0}};
        w.changeSelection(cells, cells.last());
        inspectMenu(false, false);
        mouse(table.viewport(), point(0, 1), QEvent::MouseButtonPress, Qt::RightButton);
        auto *header = table.horizontalHeader();
        const QPoint teacher(header->sectionViewportPosition(2) + header->sectionSize(2)/2, header->height()*3/4);
        inspectMenu(true, false);
        mouse(header->viewport(), teacher, QEvent::MouseButtonPress, Qt::RightButton);
        check(w.selection == cells, "menus keep range");
        QStringList jobs;
        w.selectPrinter = [&](QPrinter &printer)
        {
            jobs.append(printer.docName());
            return false;
        };
        mouse(header->viewport(), QPoint(teacher.x(), 3), QEvent::MouseButtonDblClick, Qt::LeftButton);
        mouse(header->viewport(), teacher, QEvent::MouseButtonDblClick, Qt::LeftButton);
        check(jobs == QStringList{"講師用予定表 2026-09-08 T3"}, "one teacher dialog for displayed day");
        mouse(table.viewport(), point(0, 0), QEvent::MouseButtonDblClick, Qt::LeftButton);
        check(jobs.size() == 2 && jobs.last() == "指導報告書" && w.selection.size() == 1, "single report dialog");
        w.selectPrinter = {};
        w.changeSelection(cells, cells.last());
        w.renderTable(true);
        check(w.selection == cells && table.selectionModel()->selectedIndexes().size() == 4, "preserve selection");
        check(w.personRow("A", "中1") >= 0 && w.personRow("A", "中2") < 0 && w.personRow("Deleted", "中1") < 0, "person key");
        w.showPerson("A", "中1");
        auto &tabs = widget<QTabWidget>(w, "mainTabWidget");
        check(tabs.currentWidget()->objectName() == "studentTab" && w.loadedStudent.Name == "A", "student navigation");
        tabs.setCurrentWidget(&widget<QWidget>(w, "scheduleTab"));
        const auto pages = w.selectedReports();
        check(pages.size() == 4 && pages.at(0).materialNames.contains("旧教材") &&
              pages.at(0).studentName == pages.at(2).studentName && pages.at(3).studentName.isEmpty(),
              "selected reports include the blank cell");
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget());
            check(dialog, "multi-page preview");
            auto *view = dialog->findChild<QPrintPreviewWidget *>();
            check(view && view->pageCount() == 4, "four preview pages");
            view->updatePreview();
            check(view->pageCount() == 4, "redraw restarts at page one");
            dialog->reject();
        });
        w.showSelectedCellGuidanceReportPrintPreview();
        const QString path = QCoreApplication::applicationDirPath() + "/batch.pdf";
        QPrinter printer(QPrinter::HighResolution);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setPageSize(QPageSize(QPageSize::A4));
        printer.setOutputFileName(path);
        const auto paint = [&](QPrinter *target) { return GuidanceReportPrint::renderPages(target, pages, w.guidanceStyle()); };
        check(paint(&printer) && paint(&printer), "repeated painting");
        QPdfDocument pdf;
        check(pdf.load(path) == QPdfDocument::Error::None && pdf.pageCount() == 4 &&
              pdf.pagePointSize(0) == QPageSize(QPageSize::A4).sizePoints() &&
              pdf.getAllText(0).text().contains("国語") && pdf.getAllText(0).text().contains("旧教材") &&
              pdf.getAllText(1).text().contains("数学") && pdf.getAllText(2).text().contains("国語") &&
              pdf.getAllText(3).text().contains("指導報告書") && !pdf.getAllText(3).text().contains("旧教材"),
              "four pages in row order including a blank form");
        pdf.close();
        const auto original = read(path);
        struct FailedPrinter : QPrinter
        {
            bool newPage() override { return false; }
        } failure;
        failure.setOutputFormat(QPrinter::PdfFormat);
        check(!paint(nullptr) && !w.renderPdfToFile(&failure, path, paint) && read(path) == original, "partial PDF discarded");
        key(Qt::Key_C, Qt::ControlModifier);
        check(w.clipboardCount == 4, "table copy shortcut");
        auto &editor = widget<QTextEdit>(w, "studentMemoTextEdit");
        const auto oldText = editor.toPlainText();
        editor.setPlainText("test");
        editor.selectAll();
        QKeyEvent cut(QEvent::KeyPress, Qt::Key_X, Qt::ControlModifier);
        QApplication::sendEvent(&editor, &cut);
        check(w.history.isEmpty() && editor.toPlainText().isEmpty() && QApplication::clipboard()->text() == "test",
              "input shortcut stays in editor");
        editor.setPlainText(oldText);
        key(Qt::Key_Delete);
        check(w.historyIndex == 1 && w.selectedReports().size() == 4 &&
              w.selectedReports().first().subjectName.isEmpty(), "cleared cells still produce reports");
        key(Qt::Key_Escape);
        key(Qt::Key_Z, Qt::ControlModifier);
        check(w.selection == cells && w.selectedReports().size() == 4 &&
              w.selectedReports().first().subjectName == "国語", "undo without selection");
        w.clearCellEditHistory();

        // 保存も選択し直しもせずに、貼り付け先をダブルクリックしてPDFに出力する。
        const QString weekPath = w.currentSchedulePath();
        const auto weekOnDisk = read(weekPath);
        const QString outputDirectory = QCoreApplication::applicationDirPath();
        QString reportPath = outputDirectory + "/pasted-report.pdf";
        const auto originalSettings = w.localSettings;
        w.localSettings["openAfterPdfExport"] = false;
        w.selectPrinter = [&](QPrinter &output)
        {
            output.setOutputFormat(QPrinter::PdfFormat);
            output.setOutputFileName(reportPath);
            return true;
        };
        w.loadCell(0, 0);
        key(Qt::Key_C, Qt::ControlModifier);
        w.loadCell(0, 1);
        key(Qt::Key_V, Qt::ControlModifier);
        mouse(table.viewport(), point(0, 1), QEvent::MouseButtonDblClick, Qt::LeftButton);
        check(pdf.load(reportPath) == QPdfDocument::Error::None && pdf.pageCount() == 1,
              "pasted cell prints immediately");
        const auto pastedText = pdf.getAllText(0).text();
        check(pastedText.contains("国語") && pastedText.contains("旧教材") && !pastedText.contains("数学") &&
              read(weekPath) == weekOnDisk, "pasted report uses the unsaved lesson and its materials");
        pdf.close();

        // 空欄を貼り付けて上書きした場合も、単独でプレビューと印刷ができる。
        w.loadCell(1, 0);
        key(Qt::Key_C, Qt::ControlModifier);
        w.loadCell(0, 1);
        key(Qt::Key_V, Qt::ControlModifier);
        auto &preview = widget<QPushButton>(w, "selectedCellGuidanceReportButton");
        check(preview.isEnabled() && widget<QAction>(w, "actionSelectedCellGuidanceReport").isEnabled(),
              "preview actions are available for a single blank cell");
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget());
            check(dialog, "single blank preview dialog");
            auto *view = dialog->findChild<QPrintPreviewWidget *>();
            check(view && view->pageCount() == 1, "single blank preview page");
            dialog->reject();
        });
        preview.click();
        reportPath = outputDirectory + "/blank-report.pdf";
        mouse(table.viewport(), point(0, 1), QEvent::MouseButtonDblClick, Qt::LeftButton);
        check(pdf.load(reportPath) == QPdfDocument::Error::None && pdf.pageCount() == 1 &&
              pdf.getAllText(0).text().contains("指導報告書") && !pdf.getAllText(0).text().contains("国語"),
              "blank paste prints one page without the previous lesson");
        pdf.close();

        // 情報不完全セルと通常セルが混在しても、入力済みの項目を残して1セルを1ページにする。
        check(w.setLessonAtCell(0, 1, {"", "中1", "英語"}), "incomplete cell fixture");
        w.changeSelection({{0, 0}, {0, 1}}, {0, 1});
        reportPath = outputDirectory + "/incomplete-report.pdf";
        w.printSelectedCellGuidanceReport();
        check(pdf.load(reportPath) == QPdfDocument::Error::None && pdf.pageCount() == 2 &&
              pdf.getAllText(0).text().contains("国語") && pdf.getAllText(1).text().contains("英語") &&
              !pdf.getAllText(1).text().contains("旧教材"), "incomplete cell prints its available fields in order");
        w.selectPrinter = {};
        w.localSettings = originalSettings;
        w.undoCellEdit();
        w.undoCellEdit();
        w.undoCellEdit();
        w.clearCellEditHistory();
    }

    static void benchmark(MainWindow &w, const QStringList &args)
    {
        const bool large = args.contains("--large");
        const int density = args.contains("--dense") ? 75 : 25;
        const int sent = args.contains("--sent") ? 100 : 0;
        w.requestEditMode();
        w.MaxStudentPerTeacher = large ? 4 : 2;
        auto &week = w.currentWeek;
        week.days = {"月", "火", "水", "木", "金", "土"};
        if (large) week.days.append("日");
        week.periods.clear();
        for (int i = 0; i < (large ? 10 : 6); ++i) week.periods.append(QString::number(i + 1));
        week.columns.clear();
        int n = 0;
        for (int d = 0; d < week.days.size(); ++d)
        {
            QVector<TeacherColumn> teachers;
            for (int c = 0; c < (large ? 20 : 5); ++c)
            {
                TeacherColumn teacher;
                teacher.teacherName = QString::number(c);
                w.initializeTeacherLessons(teacher);
                for (auto &period : teacher.lessons)
                    for (auto &lesson : period)
                        if ((n++ * 37) % 100 < density) lesson = {QString::number(n % 100), "中1", "英語", 0};
                teachers.append(teacher);
            }
            week.columns.append(teachers);
        }
        for (int i = 0; i < sent; ++i) week.sentStudents.add("中1", QString::number(i));
        w.renderTable();
        auto &table = widget<QTableWidget>(w, "scheduleTable");
        QApplication::processEvents();
        std::printf("case %d %d %d sizes %zu %zu %zu\n", n, density, sent,
                    sizeof(LessonData), sizeof(TeacherColumn), sizeof(ScheduleHistoryEntry));
        auto memory = [&] {
#ifdef Q_OS_WIN
            PROCESS_MEMORY_COUNTERS_EX info{};
            check(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&info), sizeof(info)), "process counters");
            std::printf("memory %lld %llu %llu %llu %llu\n", (long long)w.historyIndex, info.PrivateUsage,
                        info.WorkingSetSize, info.PeakPagefileUsage, info.PeakWorkingSetSize);
#endif
        };
        auto measure = [&](const char *name, int count, auto run)
        {
            QVector<qint64> times;
            for (int i = 0; i < count; ++i)
            {
                QElapsedTimer timer;
                timer.start();
                run(i);
                table.viewport()->repaint();
                times.append(timer.nsecsElapsed());
            }
            std::sort(times.begin(), times.end());
            std::printf("%s %.4f %.4f %.4f\n", name, times.at(count/2)/1e6,
                        times.at((count*95-1)/100)/1e6, times.last()/1e6);
            std::fflush(stdout);
        };
        const ScheduleCells one{{0, 0}};
        auto change = [&](int i) {
            w.setLessonAtCell(0, 0, {"測定", "中1", QString::number(i), 0});
            w.refreshScheduleCells(one);
            w.updateSameStudentHighlight();
            w.updateScheduleCellActions();
        };
        measure("warm", 20, change);
        if (args.contains("--profile"))
        {
            // 合成データで候補生成・送信比較を伴う適用・表示処理を個別に測定する。
            QVector<qint64> candidateTimes, applyTimes, drawTimes;
            for (int i = 0; i < 100; ++i)
            {
                QElapsedTimer clock;
                clock.start();
                auto candidate = week;
                w.mutableLesson(candidate, {0, 0}) = {"測定", "中1", QString::number(i), 0};
                candidateTimes.append(clock.nsecsElapsed());
                clock.start();
                w.applySnapshot(ScheduleSnapshot(candidate), one, false, false);
                applyTimes.append(clock.nsecsElapsed());
                clock.start();
                w.refreshScheduleCells(one);
                w.updateSameStudentHighlight();
                w.updateScheduleCellActions();
                table.viewport()->repaint();
                drawTimes.append(clock.nsecsElapsed());
            }
            for (auto times : {candidateTimes, applyTimes, drawTimes})
            {
                std::sort(times.begin(), times.end());
                std::printf("phase %.4f %.4f %.4f\n", times.at(50)/1e6, times.at(94)/1e6, times.last()/1e6);
            }
            return;
        }
        w.clearCellEditHistory();
        memory();
        for (int count : {100, 900, 9000})
        {
            measure("single", count, change);
            memory();
        }
        check(w.historyIndex == 10000, "history depth");
        measure("equal", 20, [&](int){ change(8999); });
        check(w.historyIndex == 10000, "no-op depth");
        measure("undo", 1000, [&](int){ w.undoCellEdit(); });
        measure("redo", 1000, [&](int){ w.redoCellEdit(); });
        for (int i = 0; i < 100; ++i) w.undoCellEdit();
        measure("branch", 1, change);
        const int width = large ? 20 : 10;
        ScheduleCells cells;
        for (int i = 0; i < (large ? 200 : 50); ++i) cells.append({i / width, i % width});
        w.changeSelection(cells, cells.first());
        w.copyCell();
        const auto batchStart = w.historyIndex;
        measure("batch", 40, [&](int i){ if (i % 2) w.pasteCell(); else w.clearCell(); });
        check(w.historyIndex == batchStart + 40, "all batch operations changed content");
        w.loadCell(0, 0);
        measure("add", 3, [&](int){ w.addTeacherColumn(); });
        measure("remove", 3, [&](int){ answerDialog(QMessageBox::Yes); w.removeColumn(w.selectedColumn); });
        measure("week", 1, [&](int){ check(w.loadScheduleFromFile(week.monday.addDays(7)), "benchmark next"); });
        check(w.history.isEmpty(), "release");
        memory();
    }
};
