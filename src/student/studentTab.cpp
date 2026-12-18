#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QApplication>
#include <QItemSelectionModel>
#include <QComboBox>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QInputDialog>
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
#include <QTextEdit>
#include <QTimer>

#include <algorithm>
#include <optional>

namespace
{
	// カンマや読点で区切られた教材名を重複のない一覧にする
	QStringList splitMaterials(const QString &text)
	{
		QString normalized = text;
		normalized.replace("、", ",");
		normalized.replace("，", ",");

		QStringList materials;

		for (const QString &part : normalized.split(',', Qt::SkipEmptyParts))
		{
			const QString material = part.trimmed();

			if (!material.isEmpty() && !materials.contains(material))
			{
				materials.append(material);
			}
		}

		return materials;
	}

	// 教科マスターから教材未設定の生徒教科一覧を作る
	QVector<StudentSubjectData> defaultStudentSubjects(const QStringList &subjects)
	{
		QVector<StudentSubjectData> result;

		for (const QString &subject : subjects)
		{
			const QString subjectName = subject.trimmed();

			if (subjectName.isEmpty())
			{
				continue;
			}

			StudentSubjectData subjectData;
			subjectData.subjectName = subjectName;
			result.append(subjectData);
		}

		return result;
	}

	// 生徒の教科と教材を編集欄用の複数行テキストへ変換する
	QString studentSubjectsToText(
		const QVector<StudentSubjectData> &studentSubjects,
		const QStringList &defaultSubjects)
	{
		const QVector<StudentSubjectData> displaySubjects =
			studentSubjects.isEmpty()
				? defaultStudentSubjects(defaultSubjects)
				: studentSubjects;
		QStringList lines;

		for (const StudentSubjectData &subject : displaySubjects)
		{
			const QString subjectName = subject.subjectName.trimmed();

			if (subjectName.isEmpty())
			{
				continue;
			}

			QString line = subjectName + ":";

			if (!subject.materials.isEmpty())
			{
				line += " " + subject.materials.join(", ");
			}

			lines.append(line);
		}

		return lines.join('\n');
	}

	// 編集欄の複数行テキストから生徒の教科と教材を読み取る
	QVector<StudentSubjectData> studentSubjectsFromText(const QString &text)
	{
		QVector<StudentSubjectData> result;

		for (const QString &rawLine : text.split('\n'))
		{
			const QString line = rawLine.trimmed();

			if (line.isEmpty())
			{
				continue;
			}

			int separatorIndex = line.indexOf(':');
			const int fullWidthSeparatorIndex = line.indexOf(QChar(0xff1a));

			if (separatorIndex < 0 ||
				(fullWidthSeparatorIndex >= 0 &&
				 fullWidthSeparatorIndex < separatorIndex))
			{
				separatorIndex = fullWidthSeparatorIndex;
			}

			StudentSubjectData subject;

			if (separatorIndex >= 0)
			{
				subject.subjectName = line.left(separatorIndex).trimmed();
				subject.materials = splitMaterials(line.mid(separatorIndex + 1));
			}
			else
			{
				subject.subjectName = line;
			}

			if (!subject.subjectName.isEmpty())
			{
				result.append(subject);
			}
		}

		return result;
	}

	// 教材欄に現れる同名教科の順番で、保存済みのメモを一つずつ引き継ぐ。
	void preserveLessonMemos(QVector<StudentSubjectData> &edited, const QVector<StudentSubjectData> &registered)
	{
		QHash<QString, QList<QString>> memos;
		for (const StudentSubjectData &subject : registered)
		{
			memos[subject.subjectName.trimmed()].append(subject.lessonMemo);
		}

		for (StudentSubjectData &subject : edited)
		{
			auto existing = memos.find(subject.subjectName);
			if (existing != memos.end() && !existing->isEmpty())
			{
				subject.lessonMemo = existing->takeFirst();
			}
		}
	}

	// 生徒データを保存用JSONへ変換する
	QJsonObject studentToJson(const StudentData &student)
	{
		QJsonObject object;
		object["name"] = student.Name;
		object["grade"] = student.Grade;
		object["gender"] = student.gender;
		object["memo"] = student.memo;
		object["school"] = student.school;

		QJsonArray subjects;

		for (const StudentSubjectData &subject : student.subjects)
		{
			QJsonObject subjectObject;
			subjectObject["subjectName"] = subject.subjectName;
			subjectObject["lessonMemo"] = subject.lessonMemo;

			QJsonArray materials;

			for (const QString &material : subject.materials)
			{
				const QString materialName = material.trimmed();

				if (!materialName.isEmpty())
				{
					materials.append(materialName);
				}
			}

			subjectObject["materials"] = materials;
			subjects.append(subjectObject);
		}

		object["subjects"] = subjects;
		return object;
	}

	// JSONから新旧形式に対応した生徒データを読み取る
	StudentData jsonToStudent(const QJsonObject &object)
	{
		StudentData student;
		student.Name = object.value("name").toString();
		student.Grade = object.value("grade").toInt();
		student.gender = object.value("gender").toInt();
		student.memo = object.value("memo").toString();
		student.school = object.value("school").toString();

		for (const QJsonValue &value : object.value("subjects").toArray())
		{
			StudentSubjectData subject;

			if (value.isString())
			{
				subject.subjectName = value.toString();
			}
			else if (value.isObject())
			{
				const QJsonObject subjectObject = value.toObject();
				subject.subjectName =
					subjectObject.value("subjectName").toString(
						subjectObject.value("name").toString());
				subject.lessonMemo = subjectObject.value("lessonMemo").toString();
				// 旧データに項目がなければ空欄として扱う。

				for (const QJsonValue &materialValue :
					 subjectObject.value("materials").toArray())
				{
					const QString material =
						materialValue.toString().trimmed();

					if (!material.isEmpty())
					{
						subject.materials.append(material);
					}
				}
			}

			if (!subject.subjectName.trimmed().isEmpty())
			{
				student.subjects.append(subject);
			}
		}

		return student;
	}

	// 指定学年の生徒グループがある位置を返す
	int findGradeGroup(
		const QVector<GradeStudents> &allStudents,
		const QString &grade)
	{
		for (int i = 0; i < allStudents.size(); ++i)
		{
			if (allStudents[i].Grade == grade)
			{
				return i;
			}
		}

		return -1;
	}

	struct StudentSubjectPosition
	{
		int grade;
		qsizetype student;
		qsizetype subject;
	};

	// 教材・授業メモの参照と保存で、同じ生徒の最初の同名教科を探す。
	std::optional<StudentSubjectPosition> findStudentSubject(
		const QVector<GradeStudents> &students, const QString &grade,
		const QString &studentName, const QString &subjectName)
	{
		const QString name = studentName.trimmed();
		if (grade.isEmpty() || name.isEmpty() || subjectName.isEmpty()) return std::nullopt;

		for (int gradeIndex = 0; gradeIndex < students.size(); ++gradeIndex)
		{
			if (students[gradeIndex].Grade != grade) continue;

			const auto &group = students[gradeIndex].students;
			for (qsizetype i = 0; i < group.size(); ++i)
			{
				if (group[i].Name.trimmed() != name) continue;

				const auto &subjects = group[i].subjects;
				for (qsizetype j = 0; j < subjects.size(); ++j)
				{
					if (subjects[j].subjectName == subjectName) return StudentSubjectPosition{gradeIndex, i, j};
				}
				return std::nullopt;
			}
		}

		return std::nullopt;
	}

	// 生徒タブで編集する教科名・教材とその順序を比較する。
	bool studentSubjectsEqual(
		const QVector<StudentSubjectData> &a,
		const QVector<StudentSubjectData> &b)
	{
		if (a.size() != b.size())
		{
			return false;
		}

		for (int i = 0; i < a.size(); ++i)
		{
			if (a[i].subjectName != b[i].subjectName ||
				a[i].materials != b[i].materials)
			{
				return false;
			}
		}

		return true;
	}

	// 2つの生徒データの内容が同じか確認する
	bool studentDataEqual(const StudentData &a, const StudentData &b)
	{
		return a.Name == b.Name &&
			a.Grade == b.Grade &&
			a.gender == b.gender &&
			a.memo == b.memo &&
			a.school == b.school &&
			studentSubjectsEqual(a.subjects, b.subjects);
	}
}

// 生徒を設定の学年順と学年内の氏名順に並べる。
void MainWindow::sortStudentList(QVector<GradeStudents> &students) const
{
	std::sort(
		students.begin(),
		students.end(),
		[this](const GradeStudents &a, const GradeStudents &b)
		{
			const int aIndex = grades.indexOf(a.Grade);
			const int bIndex = grades.indexOf(b.Grade);

			if (aIndex < 0 && bIndex < 0)
			{
				return a.Grade < b.Grade;
			}

			if (aIndex < 0)
			{
				return false;
			}

			if (bIndex < 0)
			{
				return true;
			}

			return aIndex < bIndex;
		});

	for (GradeStudents &gradeStudents : students)
	{
		std::stable_sort(
			gradeStudents.students.begin(),
			gradeStudents.students.end(),
			[](const StudentData &a, const StudentData &b)
			{
				return QString::localeAwareCompare(a.Name, b.Name) < 0;
			});
	}
}

// 生徒を画面と同じ順に並べてファイルへ保存する。
bool MainWindow::saveStudentsToFile(const QVector<GradeStudents> &studentsToSave)
{
	QVector<GradeStudents> sortedStudents = studentsToSave;
	sortStudentList(sortedStudents);

	QJsonArray gradeArray;

	for (const GradeStudents &gradeStudents : sortedStudents)
	{
		QJsonObject gradeObject;
		gradeObject["grade"] = gradeStudents.Grade;

		QJsonArray studentsArray;

		for (const StudentData &student : gradeStudents.students)
		{
			studentsArray.append(studentToJson(student));
		}

		gradeObject["students"] = studentsArray;
		gradeArray.append(gradeObject);
	}

	QJsonObject root;
	root["version"] = 2;
	root["gradeStudents"] = gradeArray;

	return writeDataFile(dataFilePath("students"), QJsonDocument(root).toJson(QJsonDocument::Indented));
}

// 生徒タブの入力欄・一覧・操作を初期化する
void MainWindow::setupStudentTab()
{
	ui->studentGradeComboBox->clear();
	ui->studentGradeComboBox->addItem("");
	ui->studentGradeComboBox->addItems(grades);

	ui->studenGenderComboBox->clear();
	ui->studenGenderComboBox->addItem("");
	ui->studenGenderComboBox->addItems(genders);
	loadSchoolList();
	updateSchoolComboBox();

	ui->studentListView->setModel(
		new QStandardItemModel(ui->studentListView));
	ui->studentListView->setEditTriggers(QAbstractItemView::NoEditTriggers);

	connect(
		ui->studentApplyButton,
		&QPushButton::clicked,
		this,
		&MainWindow::saveStudent);

	connect(
		ui->studentDeleteButton,
		&QPushButton::clicked,
		this,
		&MainWindow::removeStudent);

	connect(
		ui->studentScheduleFromListButton,
		&QPushButton::clicked,
		this,
		&MainWindow::copySelectedStudentScheduleToClipboard);

	studentDeselectTimer = new QTimer(this);
	studentDeselectTimer->setSingleShot(true);
	studentDeselectTimer->setTimerType(Qt::PreciseTimer);

	connect(studentDeselectTimer, &QTimer::timeout, this, [this]()
	{
		const QModelIndex index = ui->studentListView->currentIndex();

		if (!ui->studentListView->hasFocus() || !index.isValid() ||
			index.data(Qt::UserRole).toInt() != loadedStudentGradeIndex ||
			index.data(Qt::UserRole + 1).toInt() != loadedStudentIndex)
		{
			return;
		}

		if (confirmStudentEditorChanges())
		{
			clearStudentEntry();
		}
	});

	connect(ui->studentListView->selectionModel(), &QItemSelectionModel::currentChanged,
		studentDeselectTimer, &QTimer::stop);
	connect(ui->studentListView->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]()
	{
		if (!heldStudentInput) return;
		// クリックで処理されないキーボード選択や空白での解除も、保持中は確認する。
		QTimer::singleShot(0, this, [this]()
		{
			if (!heldStudentInput || QApplication::activeModalWidget()) return;
			const auto selected = ui->studentListView->selectionModel()->selectedIndexes();
			if (selected.isEmpty() && loadedStudentIndex < 0) return;
			loadStudent(selected.isEmpty() ? -1 : selected.first().row());
		});
	});
	connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *)
	{
		if (!ui->studentListView->hasFocus())
		{
			studentDeselectTimer->stop();
		}
	});

	connect(ui->studentListView, &QListView::clicked, this, [this](const QModelIndex &index)
	{
		studentDeselectTimer->stop();

		if (index.data(Qt::UserRole).toInt() == loadedStudentGradeIndex &&
			index.data(Qt::UserRole + 1).toInt() == loadedStudentIndex)
		{
			// 選択中の行だけ解除を遅らせ、ダブルクリックなら取り消す。
			studentDeselectTimer->start(QApplication::doubleClickInterval());
			return;
		}

		loadStudent(index.row());
	});

	connect(ui->studentListView, &QListView::doubleClicked, this, [this](const QModelIndex &index)
	{
		studentDeselectTimer->stop();

		// 最初のクリックで選択切替をキャンセルした場合は出力しない。
		if (index.isValid() &&
			index.data(Qt::UserRole).toInt() == loadedStudentGradeIndex &&
			index.data(Qt::UserRole + 1).toInt() == loadedStudentIndex)
		{
			ui->studentListView->setCurrentIndex(index);
			copySelectedStudentScheduleToClipboard();
		}
	});


	loadStudent();
	renderStudentList();
	clearStudentEntry();
}

// 学年と生徒名の一覧を現在のデータで描画する
void MainWindow::renderStudentList()
{
	studentDeselectTimer->stop();

	auto *model =
		qobject_cast<QStandardItemModel *>(ui->studentListView->model());

	if (model == nullptr)
	{
		return;
	}

	populateStudentList(*model);
}

// 両方の生徒一覧で学年・氏名の表示と生徒の参照位置を揃える。
void MainWindow::populateStudentList(QStandardItemModel &model) const
{
	model.clear();

	for (int gradeIndex = 0; gradeIndex < allStudents.size(); ++gradeIndex)
	{
		const GradeStudents &gradeStudents = allStudents[gradeIndex];

		for (int studentIndex = 0;
			 studentIndex < gradeStudents.students.size();
			 ++studentIndex)
		{
			const StudentData &student =
				gradeStudents.students[studentIndex];

			auto *item = new QStandardItem(
				QString("%1 | %2").arg(gradeStudents.Grade, student.Name));

			item->setData(gradeIndex, Qt::UserRole);
			item->setData(studentIndex, Qt::UserRole + 1);
			model.appendRow(item);
		}
	}
}

// 一覧で指定された生徒を編集欄へ読み込む
void MainWindow::loadStudent(int index)
{
	if (switchingHeldStudent) return;
	const QScopedValueRollback<bool> switching(switchingHeldStudent, heldStudentInput);
	studentDeselectTimer->stop();

	auto *model =
		qobject_cast<QStandardItemModel *>(ui->studentListView->model());

	if (model == nullptr || index < 0 || index >= model->rowCount())
	{
		if (heldStudentInput && !confirmStudentEditorChanges())
		{
			restoreStudentSelection();
			return;
		}
		clearStudentEntry();
		return;
	}

	const QModelIndex requestedModelIndex = model->index(index, 0);
	const int requestedGradeIndex =
		requestedModelIndex.data(Qt::UserRole).toInt();
	const int requestedStudentIndex =
		requestedModelIndex.data(Qt::UserRole + 1).toInt();

	if (requestedGradeIndex < 0 ||
		requestedGradeIndex >= allStudents.size() ||
		requestedStudentIndex < 0 ||
		requestedStudentIndex >=
			allStudents[requestedGradeIndex].students.size())
	{
		clearStudentEntry();
		return;
	}

	if (loadedStudentGradeIndex == requestedGradeIndex &&
		loadedStudentIndex == requestedStudentIndex)
	{
		return;
	}

	const QString requestedGrade = allStudents[requestedGradeIndex].Grade;
	const QString requestedStudentName =
		allStudents[requestedGradeIndex].students[requestedStudentIndex].Name;

	if (!confirmStudentEditorChanges())
	{
		restoreStudentSelection();
		return;
	}

	heldStudentInput = false;
	heldStudentSubjects.reset();
	heldStudentMemo.reset();
	model = qobject_cast<QStandardItemModel *>(ui->studentListView->model());

	if (model == nullptr)
	{
		clearStudentEntry();
		return;
	}

	index = -1;

	for (int row = 0; row < model->rowCount(); ++row)
	{
		const QModelIndex rowIndex = model->index(row, 0);
		const int rowGradeIndex = rowIndex.data(Qt::UserRole).toInt();
		const int rowStudentIndex = rowIndex.data(Qt::UserRole + 1).toInt();

		if (rowGradeIndex < 0 || rowGradeIndex >= allStudents.size() ||
			rowStudentIndex < 0 ||
			rowStudentIndex >= allStudents[rowGradeIndex].students.size())
		{
			continue;
		}

		const GradeStudents &gradeStudents = allStudents[rowGradeIndex];
		const StudentData &student = gradeStudents.students[rowStudentIndex];

		if (gradeStudents.Grade == requestedGrade &&
			student.Name == requestedStudentName)
		{
			index = row;
			ui->studentListView->setCurrentIndex(rowIndex);
			break;
		}
	}

	if (index < 0)
	{
		clearStudentEntry();
		return;
	}

	const QModelIndex modelIndex = model->index(index, 0);
	const int gradeIndex = modelIndex.data(Qt::UserRole).toInt();
	const int studentIndex = modelIndex.data(Qt::UserRole + 1).toInt();

	if (gradeIndex < 0 || gradeIndex >= allStudents.size() ||
		studentIndex < 0 ||
		studentIndex >= allStudents[gradeIndex].students.size())
	{
		clearStudentEntry();
		return;
	}

	const StudentData &student =
		allStudents[gradeIndex].students[studentIndex];

	ui->studentNameInput->setText(student.Name);
	ui->studentGradeComboBox->setCurrentText(allStudents[gradeIndex].Grade);
	ui->studenGenderComboBox->setCurrentIndex(student.gender);
	ui->studentSchoolComboBox->setCurrentText(student.school);
	// 登録済みの教科だけを表示し、未登録の欄は空のままにする。
	ui->studentSubjectsTextEdit->setPlainText(
		studentSubjectsToText(student.subjects, {}));
	ui->studentMemoTextEdit->setPlainText(student.memo);
	loadedStudentGradeIndex = gradeIndex;
	loadedStudentIndex = studentIndex;
	loadedStudentGrade = allStudents[gradeIndex].Grade;
	loadedStudent = studentFromEditor();
	updateStudentEditorUi();
}

void MainWindow::restoreStudentSelection()
{
	auto *view = ui->studentListView;
	const QSignalBlocker selectionSignals(view->selectionModel());
	for (int row = 0; row < view->model()->rowCount(); ++row)
	{
		const QModelIndex index = view->model()->index(row, 0);
		if (index.data(Qt::UserRole).toInt() == loadedStudentGradeIndex &&
			index.data(Qt::UserRole + 1).toInt() == loadedStudentIndex)
		{
			view->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
			view->viewport()->update();
			return;
		}
	}
	view->selectionModel()->clear();
	view->viewport()->update();
}

// 選択中の生徒を編集欄へ再表示する
void MainWindow::renderStudentEntry()
{
	loadStudent(ui->studentListView->currentIndex().row());
}

// 生徒の選択と編集欄を新規入力状態へ戻す
void MainWindow::clearStudentEntry()
{
	studentDeselectTimer->stop();
	heldStudentInput = false;
	heldStudentSubjects.reset();
	heldStudentMemo.reset();
	loadedStudentGradeIndex = -1;
	loadedStudentIndex = -1;
	ui->studentListView->clearSelection();
	ui->studentListView->setCurrentIndex(QModelIndex());
	ui->studentNameInput->clear();
	ui->studentGradeComboBox->setCurrentIndex(0);
	ui->studenGenderComboBox->setCurrentIndex(0);
	ui->studentSchoolComboBox->setCurrentText("");
	ui->studentSubjectsTextEdit->setPlainText(
		studentSubjectsToText(QVector<StudentSubjectData>(), subjects));
	ui->studentMemoTextEdit->clear();
	loadedStudentGrade = ui->studentGradeComboBox->currentText();
	loadedStudent = studentFromEditor();
	updateStudentEditorUi();
}

// 閲覧モードでは、選択した生徒のメモと教科・教材だけを入力できる。
void MainWindow::updateStudentEditorUi()
{
	const bool isUpdate = loadedStudentGradeIndex >= 0 && loadedStudentIndex >= 0;
	const bool editable = !scheduleEditLocked;
	const bool canSave = editable || isUpdate;
	ui->studentNameInput->setEnabled(editable);
	ui->studentGradeComboBox->setEnabled(editable);
	ui->studenGenderComboBox->setEnabled(editable);
	ui->studentSchoolComboBox->setEnabled(editable);
	ui->studentSubjectsTextEdit->setEnabled(canSave);
	ui->studentMemoTextEdit->setEnabled(canSave);
	ui->studentApplyButton->setEnabled(canSave);
	ui->studentDeleteButton->setEnabled(editable);
	ui->studentApplyButton->setText(isUpdate ? "変更" : "追加");
	ui->studentApplyButton->setToolTip(scheduleEditLocked && isUpdate
		? "メモと教科・教材を保存します。教科数は変更できません。"
		: isUpdate
			? "選択中の生徒を入力内容で変更します。変更後も選択を保持します。"
			: "入力内容で生徒を追加します。追加した生徒が選択されます。");
}

// 生徒の選択を維持したまま、破棄を選んだ入力を読み込み時の内容に戻す。
void MainWindow::restoreStudentEditor()
{
	if (loadedStudentGradeIndex < 0 || loadedStudentIndex < 0)
	{
		clearStudentEntry();
		return;
	}
	if (!heldStudentInput)
	{
		ui->studentNameInput->setText(loadedStudent.Name);
		ui->studentGradeComboBox->setCurrentText(loadedStudentGrade);
		ui->studenGenderComboBox->setCurrentIndex(loadedStudent.gender);
		ui->studentSchoolComboBox->setCurrentText(loadedStudent.school);
	}
	ui->studentSubjectsTextEdit->setPlainText(studentSubjectsToText(loadedStudent.subjects, {}));
	ui->studentMemoTextEdit->setPlainText(loadedStudent.memo);
}

// 選択中の生徒を確認後に削除する
void MainWindow::removeStudent()
{
	if (!ensureEditMode("生徒の削除"))
		return;

	const QModelIndex modelIndex = ui->studentListView->currentIndex();

	if (!modelIndex.isValid())
	{
		QMessageBox::information(
			this,
			"削除",
			"削除する生徒を一覧から選択してください。");
		return;
	}

	const int gradeIndex = modelIndex.data(Qt::UserRole).toInt();
	const int studentIndex = modelIndex.data(Qt::UserRole + 1).toInt();

	if (gradeIndex < 0 || gradeIndex >= allStudents.size() ||
		studentIndex < 0 ||
		studentIndex >= allStudents[gradeIndex].students.size())
	{
		return;
	}

	const QString name =
		allStudents[gradeIndex].students[studentIndex].Name;

	const auto answer = QMessageBox::question(
		this,
		"生徒を削除",
		QString("%1 を削除します。").arg(name),
		QMessageBox::Yes | QMessageBox::No,
		QMessageBox::No);

	if (answer != QMessageBox::Yes)
	{
		return;
	}

	if (!saveLessonMemo()) return;

	const auto previousStudents = allStudents;
	allStudents[gradeIndex].students.removeAt(studentIndex);

	if (allStudents[gradeIndex].students.isEmpty())
	{
		allStudents.removeAt(gradeIndex);
	}

	if (!saveStudentsToFile(allStudents))
	{
		allStudents = previousStudents;
		QMessageBox::warning(
			this,
			"保存エラー",
			"生徒データを保存できませんでした。");
		return;
	}

	renderStudentList();
	clearStudentEntry();

	refreshScheduleStudentChoices();

	statusBar()->showMessage("生徒を削除しました", 2000);
}

// 生徒編集欄の入力内容をデータとして取得する
StudentData MainWindow::studentFromEditor() const
{
	StudentData student;
	student.Name = ui->studentNameInput->text().trimmed();
	student.Grade = ui->studentGradeComboBox->currentIndex();
	student.gender = ui->studenGenderComboBox->currentIndex();
	student.memo = ui->studentMemoTextEdit->toPlainText();
	student.school = ui->studentSchoolComboBox->currentText().trimmed();
	student.subjects =
		studentSubjectsFromText(ui->studentSubjectsTextEdit->toPlainText());
	return student;
}

// 生徒編集欄に未反映の変更があるか確認する
bool MainWindow::studentEditorHasChanges() const
{
	if (heldStudentInput)
	{
		if (loadedStudentGradeIndex < 0 || loadedStudentIndex < 0) return false;
		const auto editor = studentFromEditor();
		return editor.memo != loadedStudent.memo || !studentSubjectsEqual(editor.subjects, loadedStudent.subjects);
	}
	return loadedStudentGrade != ui->studentGradeComboBox->currentText() ||
		!studentDataEqual(loadedStudent, studentFromEditor());
}

// 生徒編集欄の変更を反映するか確認する
bool MainWindow::confirmStudentEditorChanges(bool includeHeldInput)
{
	if (heldStudentInput && includeHeldInput && !confirmDiscardHeldInput("選択を切り替え"))
		return false;

	if (!studentEditorHasChanges())
	{
		return true;
	}

	const auto answer = QMessageBox::question(
		this,
		"生徒データの変更",
		"選択中の生徒データが変更されています。\n変更を反映しますか？",
		QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
		QMessageBox::Yes);

	if (answer == QMessageBox::Cancel)
	{
		return false;
	}

	if (answer == QMessageBox::Yes)
	{
		const auto result = saveStudentFromEditor();
		return result == EditorSaveResult::Saved || result == EditorSaveResult::Unchanged;
	}

	restoreStudentEditor();
	return true;
}

// 閲覧中も編集できる欄は、登録済みの生徒の内容から編集を始める。
void MainWindow::holdStudentInput()
{
	heldStudentInput = true;
	if (loadedStudentGradeIndex < 0 || loadedStudentIndex < 0) return;

	const QString registeredSubjects = studentSubjectsToText(loadedStudent.subjects, {});
	const QString inputSubjects = ui->studentSubjectsTextEdit->toPlainText();
	const QString inputMemo = ui->studentMemoTextEdit->toPlainText();
	if (inputSubjects != registeredSubjects)
	{
		heldStudentSubjects = inputSubjects;
		ui->studentSubjectsTextEdit->setPlainText(registeredSubjects);
	}
	if (inputMemo != loadedStudent.memo)
	{
		heldStudentMemo = inputMemo;
		ui->studentMemoTextEdit->setPlainText(loadedStudent.memo);
	}
}

// 同じ欄に新しい閲覧中の入力があれば、上書きする前に既存の反映確認を行う。
bool MainWindow::resumeStudentInput()
{
	if (!heldStudentInput) return true;
	const bool overlappingInput =
		(heldStudentSubjects && !studentSubjectsEqual(studentFromEditor().subjects, loadedStudent.subjects)) ||
		(heldStudentMemo && ui->studentMemoTextEdit->toPlainText() != loadedStudent.memo);
	if (overlappingInput && !confirmStudentEditorChanges(false)) return false;

	if (heldStudentSubjects) ui->studentSubjectsTextEdit->setPlainText(*heldStudentSubjects);
	if (heldStudentMemo) ui->studentMemoTextEdit->setPlainText(*heldStudentMemo);
	heldStudentSubjects.reset();
	heldStudentMemo.reset();
	heldStudentInput = false;
	return true;
}

// 生徒編集欄の内容を更新または新規追加して保存する
MainWindow::EditorSaveResult MainWindow::saveStudentFromEditor(bool forViewMode)
{
	studentDeselectTimer->stop();

	if ((forViewMode || heldStudentInput) && !studentEditorHasChanges())
		return EditorSaveResult::Unchanged;
	if (!forViewMode && !saveLessonMemo()) return EditorSaveResult::Error;

	const bool isUpdate =
		loadedStudentGradeIndex >= 0 &&
		loadedStudentGradeIndex < allStudents.size() &&
		loadedStudentIndex >= 0 &&
		loadedStudentIndex < allStudents[loadedStudentGradeIndex].students.size();

	if (!isUpdate && !ensureEditMode("生徒の追加"))
		return EditorSaveResult::Error;

	const auto invalidInput = [this, forViewMode](const QString &message)
	{
		if (!forViewMode) QMessageBox::warning(this, "入力エラー", message);
		return EditorSaveResult::InvalidInput;
	};

	StudentData student = studentFromEditor();
	QString grade = ui->studentGradeComboBox->currentText();

	if (isUpdate)
	{
		// 時間割で更新または削除されたメモも反映するため、現在の登録データを使う。
		preserveLessonMemos(student.subjects, allStudents[loadedStudentGradeIndex].students[loadedStudentIndex].subjects);
	}

	if (scheduleEditLocked)
	{
		const GradeStudents &group = allStudents[loadedStudentGradeIndex];
		const StudentData &registered = group.students[loadedStudentIndex];
		const bool subjectsChanged = !studentSubjectsEqual(student.subjects, loadedStudent.subjects);
		if (subjectsChanged && student.subjects.size() != registered.subjects.size())
		{
			ensureEditMode("教科数の変更");
			return EditorSaveResult::InvalidInput;
		}

		// 無効化した入力欄の値を使わず、許可された項目だけを登録データへ反映する。
		StudentData updated = registered;
		updated.memo = student.memo;
		if (subjectsChanged)
		{
			updated.subjects = student.subjects;
		}
		student = updated;
		grade = group.Grade;
	}

	const QString &name = student.Name;

	if (name.isEmpty())
	{
		return invalidInput("生徒名を入力してください。");
	}

	if (grade.isEmpty())
	{
		return invalidInput("学年を選択してください。");
	}

	QVector<GradeStudents> updatedStudents = allStudents;

    for (int g = 0; g < allStudents.size(); ++g)
        for (int i = 0; i < allStudents[g].students.size(); ++i)
            if (!(isUpdate && g == loadedStudentGradeIndex && i == loadedStudentIndex) &&
                allStudents[g].Grade == grade && allStudents[g].students[i].Name == name)
            {
                return invalidInput("同じ学年に同名の生徒が登録されています。区別できる名前を指定してください。");
            }

	if (isUpdate && updatedStudents[loadedStudentGradeIndex].Grade == grade)
	{
		updatedStudents[loadedStudentGradeIndex].students[loadedStudentIndex] =
			student;
	}
	else
	{
		if (isUpdate)
		{
			updatedStudents[loadedStudentGradeIndex].students.removeAt(
				loadedStudentIndex);

			if (updatedStudents[loadedStudentGradeIndex].students.isEmpty())
			{
				updatedStudents.removeAt(loadedStudentGradeIndex);
			}
		}

		int gradeIndex = findGradeGroup(updatedStudents, grade);

		if (gradeIndex < 0)
		{
			updatedStudents.append({grade, {}});
			gradeIndex = updatedStudents.size() - 1;
		}

		updatedStudents[gradeIndex].students.append(student);
	}

	if (!saveStudentsToFile(updatedStudents))
	{
		return EditorSaveResult::Error;
	}

	if (heldStudentInput)
	{
		// 閲覧中の変更を保存しても、氏名などと保持中のメモ・教科は編集欄から失わない。
		allStudents = std::move(updatedStudents);
		loadedStudent.memo = student.memo;
		loadedStudent.subjects = student.subjects;
		refreshScheduleStudentChoices();
		statusBar()->showMessage("生徒データを変更しました", 2000);
		return EditorSaveResult::Saved;
	}

	const int scroll = ui->studentListView->verticalScrollBar()->value();
	sortStudentList(updatedStudents);
	allStudents = std::move(updatedStudents);
	refreshScheduleStudentChoices();
	renderStudentList();
	clearStudentEntry();

	// 並べ替えで行順が変わっても、保存後の学年と氏名で編集対象を戻す。
	const int savedGradeIndex = findGradeGroup(allStudents, grade);
	auto *model = qobject_cast<QStandardItemModel *>(ui->studentListView->model());

	for (int row = 0; model != nullptr && row < model->rowCount(); ++row)
	{
		const QModelIndex index = model->index(row, 0);
		const int studentIndex = index.data(Qt::UserRole + 1).toInt();

		if (savedGradeIndex >= 0 &&
			index.data(Qt::UserRole).toInt() == savedGradeIndex &&
			studentIndex >= 0 && studentIndex < allStudents[savedGradeIndex].students.size() &&
			allStudents[savedGradeIndex].students[studentIndex].Name == name)
		{
			ui->studentListView->setCurrentIndex(index);
			loadStudent(row);
			break;
		}
	}

	if (forViewMode) ui->studentListView->verticalScrollBar()->setValue(scroll);
	statusBar()->showMessage(
		isUpdate ? "生徒データを変更しました" : "生徒を追加しました",
		2000);
	return EditorSaveResult::Saved;
}

// 生徒編集欄の内容を保存する
void MainWindow::saveStudent()
{
	saveStudentFromEditor();
}

// 生徒一覧をファイルから読み込む
void MainWindow::loadStudent()
{
	QByteArray bytes;
	if (!readDataFile(dataFilePath("students"), &bytes)) return;
	const QJsonDocument document = QJsonDocument::fromJson(bytes);
	allStudents.clear();

	for (const QJsonValue &gradeValue :
		 document.object().value("gradeStudents").toArray())
	{
		const QJsonObject gradeObject = gradeValue.toObject();
		GradeStudents gradeStudents;
		gradeStudents.Grade = gradeObject.value("grade").toString();

		if (gradeStudents.Grade.isEmpty())
		{
			continue;
		}

		for (const QJsonValue &studentValue :
			 gradeObject.value("students").toArray())
		{
			const StudentData student =
				jsonToStudent(studentValue.toObject());

			if (!student.Name.trimmed().isEmpty())
			{
				gradeStudents.students.append(student);
			}
		}

		if (!gradeStudents.students.isEmpty())
		{
			allStudents.append(gradeStudents);
		}
	}
	sortStudentList(allStudents);
	refreshScheduleStudentChoices();
}

// 指定した生徒に登録された教科名を返す
QStringList MainWindow::subjectNamesForStudent(
	const QString &grade,
	const QString &studentName) const
{
	StudentData student;

	if (!findStudentData(grade, studentName, &student))
	{
		return subjects;
	}

	QStringList result;

	for (const StudentSubjectData &subject : student.subjects)
	{
		const QString subjectName = subject.subjectName.trimmed();

		if (!subjectName.isEmpty() && !result.contains(subjectName))
		{
			result.append(subjectName);
		}
	}

	return result.isEmpty() ? subjects : result;
}

// 指定した生徒と教科に登録された教材名を返す
QStringList MainWindow::materialNamesForStudentSubject(
	const QString &grade,
	const QString &studentName,
	const QString &subjectName) const
{
	const StudentSubjectData *subject = studentSubjectFor(grade, studentName, subjectName);
	return subject ? subject->materials : QStringList();
}

// 生徒データの現在値を参照し、重複教科があれば最初の登録を使う。
const StudentSubjectData *MainWindow::studentSubjectFor(const QString &grade, const QString &studentName, const QString &subjectName) const
{
	const auto position = findStudentSubject(allStudents, grade, studentName, subjectName);
	if (!position) return nullptr;

	return &allStudents[position->grade].students[position->student].subjects[position->subject];
}

// 既存の安全な保存処理が成功してから、メモリ上の生徒データを確定する。
bool MainWindow::saveStudentSubjectLessonMemo(const QString &grade, const QString &studentName, const QString &subjectName, const QString &memo)
{
	const auto position = findStudentSubject(allStudents, grade, studentName, subjectName);
	if (!position) return false;

	auto updatedStudents = allStudents;
	updatedStudents[position->grade].students[position->student].subjects[position->subject].lessonMemo = memo;
	if (!saveStudentsToFile(updatedStudents)) return false;

	allStudents = std::move(updatedStudents);
	return true;
}

// 学校候補を更新し、入力中の学校名を保持する。
void MainWindow::updateSchoolComboBox()
{
	const QString currentSchool = ui->studentSchoolComboBox->currentText();

	ui->studentSchoolComboBox->clear();
	ui->studentSchoolComboBox->addItem("");
	ui->studentSchoolComboBox->addItems(schools);
	ui->studentSchoolComboBox->setEditable(true);

	ui->studentSchoolComboBox->setCurrentText(currentSchool);
}

// 入力された学校名を学校一覧へ追加する
bool MainWindow::addSchool(QWidget *parent)
{
	if (!ensureEditMode("学校の追加"))
		return false;

	const QString currentSchool = ui->studentSchoolComboBox->currentText().trimmed();
	const QString school = QInputDialog::getText(
		parent,
		"学校の追加",
		"追加する学校名",
		QLineEdit::Normal,
		currentSchool)
							   .trimmed();

	if (school.isEmpty())
	{
		return false;
	}

	if (schools.contains(school))
	{
		QMessageBox::information(parent, "学校の追加", "すでに登録されている学校です");
		return false;
	}

	const auto previousSchools = schools;
	schools.append(school);
	schools.sort();

	if (!saveSchoolList())
	{
		schools = previousSchools;
		return false;
	}
	updateSchoolComboBox();

	statusBar()->showMessage("学校を追加しました", 2000);
	return true;
}

// 選択された学校名を確認後に学校一覧から削除する
bool MainWindow::deleteSchool(const QString &school, QWidget *parent)
{
	if (!ensureEditMode("学校の削除"))
		return false;

	if (!schools.contains(school))
	{
		QMessageBox::information(parent, "学校の削除", "学校一覧に登録されていません");
		return false;
	}

	const auto answer = QMessageBox::question(
		parent,
		"学校を削除",
		QString("%1 を学校一覧から削除します。\n生徒に保存済みの学校名は変更されません。").arg(school),
		QMessageBox::Yes | QMessageBox::No,
		QMessageBox::No);

	if (answer != QMessageBox::Yes)
	{
		return false;
	}

	const auto previousSchools = schools;
	schools.removeAll(school);

	if (!saveSchoolList())
	{
		schools = previousSchools;
		return false;
	}
	updateSchoolComboBox();

	statusBar()->showMessage("学校を削除しました", 2000);
	return true;
}

// 学校一覧をファイルへ保存する
bool MainWindow::saveSchoolList()
{
	QJsonArray schoolArray;

	for (const QString &school : schools)
	{
		const QString trimmedSchool = school.trimmed();

		if (!trimmedSchool.isEmpty())
		{
			schoolArray.append(trimmedSchool);
		}
	}

	QJsonObject root;
	root["version"] = 1;
	root["schools"] = schoolArray;

	return writeDataFile(dataFilePath("school"), QJsonDocument(root).toJson(QJsonDocument::Indented));
}

// 学校一覧をファイルから読み込む
void MainWindow::loadSchoolList()
{
	QByteArray bytes;
	if (!readDataFile(dataFilePath("school"), &bytes)) return;
	const QJsonDocument document = QJsonDocument::fromJson(bytes);
	schools.clear();

	for (const QJsonValue &value : document.object().value("schools").toArray())
	{
		const QString school = value.toString().trimmed();

		if (!school.isEmpty() && !schools.contains(school))
		{
			schools.append(school);
		}
	}

	// schools.sort();
}
