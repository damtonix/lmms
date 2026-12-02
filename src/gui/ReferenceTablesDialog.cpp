/*
 * ReferenceTablesDialog.cpp - Custom (PtH-LMMS): reference tables (note frequencies, note lengths in ms per BPM)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "ReferenceTablesDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QShortcut>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

#include "Engine.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{
constexpr int Octaves = 9;          // C0 .. B8
constexpr int MinBpm = 80;
constexpr int MaxBpm = 160;

struct NoteLength
{
	const char* name;
	double quarters;   // length in quarter notes
};

// a bar = 4/4
const NoteLength NoteLengths[] = {
	{"1 Takt", 4.0}, {"1/2", 2.0}, {"1/4", 1.0}, {"1/8", 0.5}, {"1/16", 0.25}, {"1/32", 0.125},
	{"1/2\npunktiert", 3.0}, {"1/4\npunktiert", 1.5}, {"1/8\npunktiert", 0.75}, {"1/16\npunktiert", 0.375},
	{"1/4\nTriole", 2.0 / 3.0}, {"1/8\nTriole", 1.0 / 3.0}, {"1/16\nTriole", 1.0 / 6.0},
};

const char* const NoteNames[] = {"C", "C# / Db", "D", "D# / Eb", "E", "F", "F# / Gb", "G", "G# / Ab", "A",
	"A# / Bb", "B"};

QString formatNumber(double value)
{
	return QString::number(value, 'f', 2);
}
}


void ReferenceTablesDialog::showDialog(QWidget* parent)
{
	static QPointer<ReferenceTablesDialog> s_dialog;
	if (!s_dialog) { s_dialog = new ReferenceTablesDialog(parent); }
	s_dialog->show();
	s_dialog->raise();
	s_dialog->activateWindow();
}


ReferenceTablesDialog::ReferenceTablesDialog(QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Referenztabellen"));
	setAttribute(Qt::WA_DeleteOnClose);
	resize(1180, 640);

	const auto layout = new QVBoxLayout(this);
	const auto tabs = new QTabWidget(this);
	layout->addWidget(tabs);

	// --- frequencies ---
	const auto freqPage = new QWidget(tabs);
	const auto freqLayout = new QVBoxLayout(freqPage);
	const auto tuningRow = new QHBoxLayout;
	tuningRow->addWidget(new QLabel(tr("Stimmton A4 ="), freqPage));
	m_tuning = new QDoubleSpinBox(freqPage);
	m_tuning->setRange(400.0, 480.0);
	m_tuning->setDecimals(1);
	m_tuning->setSingleStep(1.0);
	m_tuning->setSuffix(" Hz");
	m_tuning->setValue(440.0);
	tuningRow->addWidget(m_tuning);
	tuningRow->addWidget(new QLabel(tr("Gleichstufig. Oktavnamen wie im Piano-Roll: C4 = mittleres C, A4 = Stimmton."),
		freqPage));
	tuningRow->addStretch();
	freqLayout->addLayout(tuningRow);
	m_frequencies = createTable(freqPage);
	freqLayout->addWidget(m_frequencies);
	tabs->addTab(freqPage, tr("Frequenzen (Hz)"));
	connect(m_tuning, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &ReferenceTablesDialog::fillFrequencies);

	// --- timing ---
	const auto timePage = new QWidget(tabs);
	const auto timeLayout = new QVBoxLayout(timePage);
	timeLayout->addWidget(new QLabel(tr("Notenlängen in Millisekunden (4/4-Takt). "
		"Die Zeile des aktuellen Projekttempos ist markiert."), timePage));
	m_timing = createTable(timePage);
	timeLayout->addWidget(m_timing);
	tabs->addTab(timePage, tr("Timing (ms pro BPM)"));
	// scrolling to the current tempo needs the visible table
	connect(tabs, &QTabWidget::currentChanged, this, [this, timePage, tabs] {
		if (tabs->currentWidget() == timePage) { QTimer::singleShot(0, this, &ReferenceTablesDialog::markCurrentTempo); }
	});

	layout->addWidget(new QLabel(tr("Zellen markieren und Strg+C (oder Rechtsklick) kopiert die Werte."), this));

	fillFrequencies();
	fillTiming();
	markCurrentTempo();
	connect(Engine::getSong(), &Song::tempoChanged, this, &ReferenceTablesDialog::markCurrentTempo);
}


QTableWidget* ReferenceTablesDialog::createTable(QWidget* parent)
{
	const auto table = new QTableWidget(parent);
	table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	table->setSelectionMode(QAbstractItemView::ExtendedSelection);
	table->setAlternatingRowColors(true);
	// the LMMS theme has a light alternate base color that is unreadable with its light text
	table->setStyleSheet("QTableWidget { background-color: #1d2024; alternate-background-color: #282c32;"
		" color: #e2e4e6; gridline-color: #3a3f45; selection-background-color: #3d6e9e; selection-color: white; }");
	table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
	table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
	table->verticalHeader()->setDefaultSectionSize(22);

	const auto shortcut = new QShortcut(QKeySequence::Copy, table);
	shortcut->setContext(Qt::WidgetWithChildrenShortcut);
	connect(shortcut, &QShortcut::activated, table, [table] { copySelection(table); });

	table->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(table, &QWidget::customContextMenuRequested, table, [table](const QPoint& pos) {
		QMenu menu(table);
		menu.addAction(tr("Kopieren"), table, [table] { copySelection(table); });
		menu.exec(table->viewport()->mapToGlobal(pos));
	});
	return table;
}


void ReferenceTablesDialog::copySelection(QTableWidget* table)
{
	const auto ranges = table->selectedRanges();
	if (ranges.isEmpty()) { return; }
	// the bounding box of the selection, tab separated (pastes into spreadsheets)
	int top = table->rowCount(), bottom = -1, left = table->columnCount(), right = -1;
	for (const auto& r : ranges)
	{
		top = std::min(top, r.topRow());
		bottom = std::max(bottom, r.bottomRow());
		left = std::min(left, r.leftColumn());
		right = std::max(right, r.rightColumn());
	}
	QStringList lines;
	for (int row = top; row <= bottom; ++row)
	{
		QStringList cells;
		for (int col = left; col <= right; ++col)
		{
			const auto item = table->item(row, col);
			cells << (item && item->isSelected() ? item->text() : QString());
		}
		lines << cells.join('\t');
	}
	QApplication::clipboard()->setText(lines.join('\n'));
}


void ReferenceTablesDialog::fillFrequencies()
{
	const double a4 = m_tuning->value();
	m_frequencies->clear();
	m_frequencies->setRowCount(12);
	m_frequencies->setColumnCount(Octaves);
	QStringList columns;
	for (int octave = 0; octave < Octaves; ++octave) { columns << tr("Oktave %1").arg(octave); }
	m_frequencies->setHorizontalHeaderLabels(columns);
	QStringList rows;
	for (const auto name : NoteNames) { rows << name; }
	m_frequencies->setVerticalHeaderLabels(rows);

	for (int octave = 0; octave < Octaves; ++octave)
	{
		for (int note = 0; note < 12; ++note)
		{
			// semitones from A4
			const int distance = (octave - 4) * 12 + note - 9;
			const double hz = a4 * std::pow(2.0, distance / 12.0);
			const auto item = new QTableWidgetItem(formatNumber(hz));
			item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
			const QString noteName = QString(NoteNames[note]).section(' ', 0, 0) + QString::number(octave);
			item->setToolTip(QString("%1 = %2 Hz").arg(noteName, formatNumber(hz)));
			if (note == 0 || distance == 0)
			{
				auto font = item->font();
				font.setBold(true);
				item->setFont(font);
			}
			m_frequencies->setItem(note, octave, item);
		}
	}
}


void ReferenceTablesDialog::fillTiming()
{
	const int count = static_cast<int>(std::size(NoteLengths));
	m_timing->setRowCount(MaxBpm - MinBpm + 1);
	m_timing->setColumnCount(count);
	QStringList columns;
	for (const auto& length : NoteLengths) { columns << length.name; }
	m_timing->setHorizontalHeaderLabels(columns);
	QStringList rows;
	for (int bpm = MinBpm; bpm <= MaxBpm; ++bpm) { rows << QString("%1 BPM").arg(bpm); }
	m_timing->setVerticalHeaderLabels(rows);

	for (int bpm = MinBpm; bpm <= MaxBpm; ++bpm)
	{
		const double quarterMs = 60000.0 / bpm;
		for (int col = 0; col < count; ++col)
		{
			const double ms = quarterMs * NoteLengths[col].quarters;
			const auto item = new QTableWidgetItem(formatNumber(ms));
			item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
			item->setToolTip(QString("%1 BPM, %2 = %3 ms (%4 Hz)")
				.arg(bpm).arg(QString(NoteLengths[col].name).replace('\n', ' '), formatNumber(ms), QString::number(1000.0 / ms, 'f', 3)));
			m_timing->setItem(bpm - MinBpm, col, item);
		}
	}
}


void ReferenceTablesDialog::showEvent(QShowEvent* event)
{
	QDialog::showEvent(event);
	// scrolling to the current tempo only works once the table has its size
	QTimer::singleShot(0, this, &ReferenceTablesDialog::markCurrentTempo);
}


void ReferenceTablesDialog::markCurrentTempo()
{
	const int current = Engine::getSong()->getTempo();
	const auto highlight = QColor(110, 80, 20);
	for (int row = 0; row < m_timing->rowCount(); ++row)
	{
		const bool isCurrent = row + MinBpm == current;
		for (int col = 0; col < m_timing->columnCount(); ++col)
		{
			const auto item = m_timing->item(row, col);
			auto font = item->font();
			font.setBold(isCurrent);
			item->setFont(font);
			item->setBackground(isCurrent ? QBrush(highlight) : QBrush());
		}
	}
	if (current >= MinBpm && current <= MaxBpm)
	{
		const auto row = current - MinBpm;
		for (int r = 0; r < m_timing->rowCount(); ++r)
		{
			m_timing->setVerticalHeaderItem(r, new QTableWidgetItem(QString(r == row ? "▶ %1 BPM" : "%1 BPM").arg(r + MinBpm)));
		}
		m_timing->scrollToItem(m_timing->item(current - MinBpm, 0), QAbstractItemView::PositionAtCenter);
	}
}

} // namespace lmms::gui
