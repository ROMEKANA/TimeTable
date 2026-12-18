#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QApplication>
#include <QFile>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QModelIndex>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QSpinBox>
#include <QTextEdit>
#include <QTimer>

namespace
{
	// 講師データを保存用JSONへ変換する
	QJsonObject teacherToJson(const TeacherData &teacher)
	{
		QJsonObject object;
		object["name"] = teacher.name;
		object["memo"] = teacher.memo;
		object["oneOnTwoRate"] = teacher.oneOnTwoRate;
		object["oneOnOneRate"] = teacher.oneOnOneRate;
		object["transportPay"] = teacher.transportPay;
		object["highSchoolAllowance"] = teacher.highSchoolAllowance;
		return object;
	}

	// JSONから講師データを読み取り、欠落した給与設定を既定値で補う
	TeacherData jsonToTeacher(
		const QJsonObject &object,
		int defaultOneOnTwoRate,
		int defaultOneOnOneRate,
		int defaultTransportPay,
		int defaultHighSchoolAllowance)
	{
		TeacherData teacher;
		teacher.name = object.value("name").toString();
		teacher.memo = object.value("memo").toString();
		teacher.oneOnTwoRate =
			qMax(0, object.value("oneOnTwoRate").toInt(defaultOneOnTwoRate));
		teacher.oneOnOneRate =
			qMax(0, object.value("oneOnOneRate").toInt(defaultOneOnOneRate));
		teacher.transportPay =
			qMax(0, object.value("transportPay").toInt(defaultTransportPay));
		teacher.highSchoolAllowance =
			qMax(0, object.value("highSchoolAllowance").toInt(defaultHighSchoolAllowance));
		return teacher;
	}

	// 2つの講師データの内容が同じか確認する
	bool teacherDataEqual(const TeacherData &a, const TeacherData &b)
	{
		return a.name == b.name &&
			a.memo == b.memo &&
			a.oneOnTwoRate == b.oneOnTwoRate &&
			a.oneOnOneRate == b.oneOnOneRate &&
			a.transportPay == b.transportPay &&
			a.highSchoolAllowance == b.highSchoolAllowance;
	}
}

// 講師一覧をファイルへ保存する
bool MainWindow::saveTeachersToFile()
{
	QJsonArray teachersArray;

	for (const TeacherData &teacher : teachers)
	{
		teachersArray.append(teacherToJson(teacher));
	}

	QJsonObject root;
	root["version"] = 2;
	root["teachers"] = teachersArray;

	return writeDataFile(dataFilePath("teachers"), QJsonDocument(root).toJson(QJsonDocument::Indented));
}

// 講師タブの一覧と操作を初期化する
void MainWindow::setupTeacherTab()
{
	for (auto *field : {ui->teacherOneOnTwoRateSpinBox, ui->teacherOneOnOneRateSpinBox,
		ui->teacherHighSchoolAllowanceSpinBox, ui->teacherTransportPaySpinBox})
		field->setMaximum(TeacherPay::Maximum);

	ui->teacherListView->setModel(new QStandardItemModel(ui->teacherListView));
	ui->teacherListView->setEditTriggers(QAbstractItemView::NoEditTriggers);

	connect(ui->teacherApplyButton, &QPushButton::clicked, this, &MainWindow::saveTeacher);
	connect(ui->teacherDeleteButton, &QPushButton::clicked, this, &MainWindow::removeTeacher);
	connect(
		ui->teacherScheduleFromListButton,
		&QPushButton::clicked,
		this,
		&MainWindow::copySelectedTeacherScheduleToClipboard);
	connect(ui->teacherListView, &QListView::clicked, this, [this](const QModelIndex &index)
			{ loadTeacher(index.row()); });
	connect(ui->teacherListView->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]()
	{
		if (!heldTeacherInput) return;
		// キーボード選択や選択解除では clicked が発生しない。
		QTimer::singleShot(0, this, [this]()
		{
			if (!heldTeacherInput || QApplication::activeModalWidget()) return;
			const auto selected = ui->teacherListView->selectionModel()->selectedIndexes();
			if (selected.isEmpty() && loadedTeacherListRow < 0) return;
			loadTeacher(selected.isEmpty() ? -1 : selected.first().row());
		});
	});

	loadTeacher();
	renderTeacherList();
	clearTeacherEntry();
}

// 講師一覧を現在のデータで描画する
void MainWindow::renderTeacherList()
{
	auto *model = qobject_cast<QStandardItemModel *>(ui->teacherListView->model());
	if (model == nullptr)
	{
		return;
	}

	model->clear();

	for (int i = 0; i < teachers.size(); ++i)
	{
		auto *item = new QStandardItem(teachers[i].name);
		item->setData(i, Qt::UserRole);
		model->appendRow(item);
	}
}

// 一覧で指定された講師を編集欄へ読み込む
void MainWindow::loadTeacher(int row)
{
	if (switchingHeldTeacher) return;
	const QScopedValueRollback<bool> switching(switchingHeldTeacher, heldTeacherInput);
	auto *model = qobject_cast<QStandardItemModel *>(ui->teacherListView->model());
	if (model == nullptr || row < 0 || row >= model->rowCount())
	{
		if (heldTeacherInput && !confirmTeacherEditorChanges())
		{
			restoreTeacherSelection();
			return;
		}
		clearTeacherEntry();
		return;
	}

	const int requestedTeacherIndex =
		model->index(row, 0).data(Qt::UserRole).toInt();
	if (requestedTeacherIndex < 0 ||
		requestedTeacherIndex >= teachers.size())
	{
		clearTeacherEntry();
		return;
	}

	if (loadedTeacherListRow == row)
	{
		return;
	}

	if (!confirmTeacherEditorChanges())
	{
		restoreTeacherSelection();
		return;
	}

	heldTeacherInput = false;
	model =
		qobject_cast<QStandardItemModel *>(ui->teacherListView->model());

	if (model == nullptr)
	{
		clearTeacherEntry();
		return;
	}

	row = -1;

	for (int listRow = 0; listRow < model->rowCount(); ++listRow)
	{
		const QModelIndex rowIndex = model->index(listRow, 0);

		if (rowIndex.data(Qt::UserRole).toInt() == requestedTeacherIndex)
		{
			row = listRow;
			ui->teacherListView->setCurrentIndex(rowIndex);
			break;
		}
	}

	if (row < 0)
	{
		clearTeacherEntry();
		return;
	}

	const int teacherIndex = model->index(row, 0).data(Qt::UserRole).toInt();
	if (teacherIndex < 0 || teacherIndex >= teachers.size())
	{
		clearTeacherEntry();
		return;
	}

	const TeacherData &teacher = teachers[teacherIndex];
	ui->teacherNameInput->setText(teacher.name);
	ui->teacherOneOnTwoRateSpinBox->setValue(teacher.oneOnTwoRate);
	ui->teacherOneOnOneRateSpinBox->setValue(teacher.oneOnOneRate);
	ui->teacherTransportPaySpinBox->setValue(teacher.transportPay);
	ui->teacherHighSchoolAllowanceSpinBox->setValue(teacher.highSchoolAllowance);
	ui->teacherMemoTextEdit->setPlainText(teacher.memo);
	loadedTeacherListRow = row;
	loadedTeacher = teacherFromEditor();
}

void MainWindow::restoreTeacherSelection()
{
	auto *view = ui->teacherListView;
	const QSignalBlocker selectionSignals(view->selectionModel());
	const QModelIndex index = view->model()->index(loadedTeacherListRow, 0);
	if (index.isValid())
		view->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
	else
		view->selectionModel()->clear();
	view->viewport()->update();
}

// 選択中の講師を編集欄へ再表示する
void MainWindow::renderTeacherEntry()
{
	loadTeacher(ui->teacherListView->currentIndex().row());
}

// 講師の選択と編集欄を新規入力状態へ戻す
void MainWindow::clearTeacherEntry()
{
	heldTeacherInput = false;
	loadedTeacherListRow = -1;
	ui->teacherListView->clearSelection();
	ui->teacherListView->setCurrentIndex(QModelIndex());
	ui->teacherNameInput->clear();
	ui->teacherOneOnTwoRateSpinBox->setValue(salaryDefaults.oneOnTwo);
	ui->teacherOneOnOneRateSpinBox->setValue(salaryDefaults.oneOnOne);
	ui->teacherTransportPaySpinBox->setValue(salaryDefaults.transport);
	ui->teacherHighSchoolAllowanceSpinBox->setValue(salaryDefaults.highSchool);
	ui->teacherMemoTextEdit->clear();
	loadedTeacher = teacherFromEditor();
}

// 金額欄の表示だけを伏せ字にし、入力欄と登録操作を閲覧モード中は無効にする。
void MainWindow::updateTeacherEditorUi()
{
	const bool editable = !scheduleEditLocked;
	ui->teacherNameInput->setEnabled(editable);
	ui->teacherMemoTextEdit->setEnabled(editable);
	ui->teacherApplyButton->setEnabled(editable);
	ui->teacherDeleteButton->setEnabled(editable);

	const auto payFields = {
		ui->teacherOneOnTwoRateSpinBox, ui->teacherOneOnOneRateSpinBox,
		ui->teacherTransportPaySpinBox, ui->teacherHighSchoolAllowanceSpinBox};
	for (QSpinBox *field : payFields)
	{
		field->findChild<QLineEdit *>()->setEchoMode(editable ? QLineEdit::Normal : QLineEdit::Password);
		field->setEnabled(editable);
	}
}

// 講師編集欄の入力内容をデータとして取得する
TeacherData MainWindow::teacherFromEditor() const
{
	TeacherData teacher;
	teacher.name = ui->teacherNameInput->text().trimmed();
	teacher.memo = ui->teacherMemoTextEdit->toPlainText();
	teacher.oneOnTwoRate = ui->teacherOneOnTwoRateSpinBox->value();
	teacher.oneOnOneRate = ui->teacherOneOnOneRateSpinBox->value();
	teacher.transportPay = ui->teacherTransportPaySpinBox->value();
	teacher.highSchoolAllowance = ui->teacherHighSchoolAllowanceSpinBox->value();
	return teacher;
}

// 講師編集欄に未反映の変更があるか確認する
bool MainWindow::teacherEditorHasChanges() const
{
	return !teacherDataEqual(loadedTeacher, teacherFromEditor());
}

// 講師編集欄の変更を反映するか確認する
bool MainWindow::confirmTeacherEditorChanges(bool includeHeldInput)
{
	if (heldTeacherInput)
		return !includeHeldInput || confirmDiscardHeldInput("選択を切り替え");

	if (!teacherEditorHasChanges())
	{
		return true;
	}

	const auto answer = QMessageBox::question(
		this,
		"講師データの変更",
		"講師編集欄の内容が変更されています。\n変更を反映しますか？",
		QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
		QMessageBox::Yes);

	if (answer == QMessageBox::Cancel)
	{
		return false;
	}

	if (answer == QMessageBox::Yes)
	{
		const auto result = saveTeacherFromEditorForRow(loadedTeacherListRow);
		return result == EditorSaveResult::Saved || result == EditorSaveResult::Unchanged;
	}

	ui->teacherNameInput->setText(loadedTeacher.name);
	ui->teacherOneOnTwoRateSpinBox->setValue(loadedTeacher.oneOnTwoRate);
	ui->teacherOneOnOneRateSpinBox->setValue(loadedTeacher.oneOnOneRate);
	ui->teacherTransportPaySpinBox->setValue(loadedTeacher.transportPay);
	ui->teacherHighSchoolAllowanceSpinBox->setValue(loadedTeacher.highSchoolAllowance);
	ui->teacherMemoTextEdit->setPlainText(loadedTeacher.memo);
	return true;
}

// 選択中の講師を確認後に削除する
void MainWindow::removeTeacher()
{
	if (!ensureEditMode("講師の削除"))
		return;

	const QModelIndex modelIndex = ui->teacherListView->currentIndex();
	if (!modelIndex.isValid())
	{
		QMessageBox::information(this, "削除", "削除する講師を一覧から選択してください。");
		return;
	}

	const int teacherIndex = modelIndex.data(Qt::UserRole).toInt();
	if (teacherIndex < 0 || teacherIndex >= teachers.size())
	{
		return;
	}

	const QString name = teachers[teacherIndex].name;
	const auto answer = QMessageBox::question(
		this,
		"講師を削除",
		QString("%1 を削除します。\nこの操作は取り消せません。").arg(name),
		QMessageBox::Yes | QMessageBox::No,
		QMessageBox::No);

	if (answer != QMessageBox::Yes)
	{
		return;
	}

	const auto previousTeachers = teachers;
	teachers.removeAt(teacherIndex);

	if (!saveTeachersToFile())
	{
		teachers = previousTeachers;
		QMessageBox::warning(this, "保存エラー", "講師データを保存できませんでした。");
		return;
	}

	renderTeacherList();
	clearTeacherEntry();
	statusBar()->showMessage("講師を削除しました", 2000);

	updateTeacherComboBox(ui->teacherComboBox);
}

// 講師編集欄の内容を指定行へ反映または新規追加する
MainWindow::EditorSaveResult MainWindow::saveTeacherFromEditorForRow(int row, bool forViewMode)
{
	if (forViewMode && !teacherEditorHasChanges()) return EditorSaveResult::Unchanged;
	if (!ensureEditMode(row < 0 ? "講師の追加" : "講師情報の変更"))
		return EditorSaveResult::Error;

	const auto invalidInput = [this, forViewMode](const QString &message)
	{
		if (!forViewMode) QMessageBox::warning(this, "入力エラー", message);
		return EditorSaveResult::InvalidInput;
	};

	const QString name = ui->teacherNameInput->text().trimmed();

	if (name.isEmpty())
	{
		return invalidInput("講師名を入力してください。");
	}

	TeacherData teacher = teacherFromEditor();

	bool isUpdate = false;
	QModelIndex modelIndex;
	auto *model =
		qobject_cast<QStandardItemModel *>(ui->teacherListView->model());

	if (model != nullptr && row >= 0 && row < model->rowCount())
	{
		modelIndex = model->index(row, 0);
	}

    const int updatedIndex = modelIndex.isValid() ? modelIndex.data(Qt::UserRole).toInt() : -1;
    for (int i = 0; i < teachers.size(); ++i)
        if (i != updatedIndex && teachers[i].name == name)
        {
            return invalidInput("同名の講師が登録されています。区別できる名前を指定してください。");
        }
    const auto previousTeachers = teachers;

	if (modelIndex.isValid())
	{
		const int teacherIndex = modelIndex.data(Qt::UserRole).toInt();

		if (teacherIndex >= 0 && teacherIndex < teachers.size())
		{
			teachers[teacherIndex] = teacher;
			isUpdate = true;
		}
	}

	if (!isUpdate)
	{
		teachers.append(teacher);
	}

	if (!saveTeachersToFile())
	{
		teachers = previousTeachers;
		return EditorSaveResult::Error;
	}

	const int scroll = ui->teacherListView->verticalScrollBar()->value();
	renderTeacherList();
	clearTeacherEntry();
	if (forViewMode)
	{
		loadTeacher(isUpdate ? updatedIndex : teachers.size() - 1);
		ui->teacherListView->verticalScrollBar()->setValue(scroll);
	}
	updateTeacherComboBox(ui->teacherComboBox);
	statusBar()->showMessage(isUpdate ? "講師データを変更しました" : "講師を追加しました", 2000);
	return EditorSaveResult::Saved;
}

// 講師編集欄の内容を保存する
void MainWindow::saveTeacher()
{
	saveTeacherFromEditorForRow(loadedTeacherListRow);
}

// 講師一覧をファイルから読み込む
void MainWindow::loadTeacher()
{
	QByteArray bytes;
	if (!readDataFile(dataFilePath("teachers"), &bytes)) return;
	const QJsonDocument document = QJsonDocument::fromJson(bytes);
	teachers.clear();

	for (const QJsonValue &value : document.object().value("teachers").toArray())
	{
		const TeacherData teacher =
			jsonToTeacher(
				value.toObject(),
				salaryDefaults.oneOnTwo,
				salaryDefaults.oneOnOne,
				salaryDefaults.transport,
				salaryDefaults.highSchool);

		if (!teacher.name.trimmed().isEmpty())
		{
			teachers.append(teacher);
		}
	}
}
