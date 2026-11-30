/*
 * CpuTopDialog.cpp - live list of the tracks sorted by CPU load (custom)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "CpuTopDialog.h"

#include <algorithm>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"

namespace lmms::gui
{

QPointer<CpuTopDialog> CpuTopDialog::s_instance;

namespace
{

bool listed(const Track* track)
{
	const auto type = track->type();
	return !track->isFreezeProxy()
		&& (type == Track::Type::Instrument || type == Track::Type::Sample || type == Track::Type::Group);
}

//! CPU time of the track itself plus the effects of the mixer channel it owns
std::int64_t totalCpu(const Track* track)
{
	std::int64_t total = track->cpuTime().total();
	const auto mixer = Engine::mixer();
	for (int i = 1; i < mixer->numChannels(); ++i)
	{
		const auto channel = mixer->mixerChannel(i);
		if (channel->m_ownerUid == track->uid())
		{
			total += channel->m_cpuTime.total();
			break;
		}
	}
	return total;
}

QColor loadColor(double load)
{
	if (load >= 60) { return QColor(255, 90, 80); }
	if (load >= 25) { return QColor(240, 200, 80); }
	return QColor(200, 205, 212);
}

} // namespace


void CpuTopDialog::showDialog(QWidget* parent)
{
	if (s_instance.isNull()) { s_instance = new CpuTopDialog(parent); }
	s_instance->show();
	s_instance->raise();
	s_instance->activateWindow();
}


CpuTopDialog::CpuTopDialog(QWidget* parent)
	: QDialog(parent)
{
	setAttribute(Qt::WA_DeleteOnClose);
	setWindowTitle(tr("CPU-Spitzenreiter"));
	resize(520, 420);

	auto layout = new QVBoxLayout(this);
	m_hint = new QLabel(this);
	m_hint->setWordWrap(true);
	layout->addWidget(m_hint);

	m_table = new QTableWidget(0, 4, this);
	m_table->setHorizontalHeaderLabels({tr("Spur"), tr("CPU"), tr("Spitze"), QString()});
	m_table->verticalHeader()->hide();
	m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m_table->setSelectionMode(QAbstractItemView::NoSelection);
	m_table->setFocusPolicy(Qt::NoFocus);
	m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
	m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
	m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
	layout->addWidget(m_table, 1);

	auto bottom = new QHBoxLayout;
	auto info = new QLabel(tr("Gemessen: Instrument, Spur-Effekte und die Effekte des eigenen Mixer-Kanals, "
		"in Prozent eines CPU-Kerns."), this);
	info->setWordWrap(true);
	bottom->addWidget(info, 1);
	auto reset = new QPushButton(tr("Spitzen zur\xc3\xbc" "cksetzen"), this);
	bottom->addWidget(reset);
	layout->addLayout(bottom);
	connect(reset, &QPushButton::clicked, this, [this] {
		for (auto& [track, stat] : m_stats) { stat.peak = stat.load; }
	});

	connect(&m_timer, &QTimer::timeout, this, &CpuTopDialog::tick);
	m_timer.start(500);
	m_clock.start();
	tick();
}


void CpuTopDialog::tick()
{
	const double elapsedNs = std::max<double>(1.0, static_cast<double>(m_clock.nsecsElapsed()));
	m_clock.restart();

	// measure all listed tracks of the song
	std::map<const Track*, Stat> stats;
	for (const auto track : Engine::getSong()->tracks())
	{
		if (!listed(track)) { continue; }
		Stat stat;
		if (auto it = m_stats.find(track); it != m_stats.end() && !it->second.track.isNull()) { stat = it->second; }
		stat.track = track;
		const auto total = totalCpu(track);
		if (stat.lastTotal >= 0)
		{
			const double raw = std::max<double>(0.0, static_cast<double>(total - stat.lastTotal)) / elapsedNs * 100.0;
			// rise fast, fall slowly (like the meters in the track headers)
			stat.load = raw > stat.load ? 0.6 * raw + 0.4 * stat.load : 0.75 * stat.load + 0.25 * raw;
			stat.peak = std::max(stat.peak, stat.load);
		}
		stat.lastTotal = total;
		stats[track] = stat;
	}
	m_stats = std::move(stats);

	// new order (kept while the mouse is over the list, so a button never jumps away under the cursor)
	std::vector<const Track*> order;
	for (const auto& [track, stat] : m_stats) { order.push_back(track); }
	std::stable_sort(order.begin(), order.end(), [this](const Track* a, const Track* b) {
		return m_stats[a].load > m_stats[b].load;
	});
	const bool sameTracks = order.size() == m_order.size()
		&& std::is_permutation(order.begin(), order.end(), m_order.begin());
	if (!sameTracks || (!m_table->underMouse() && order != m_order))
	{
		m_order = order;
		rebuildRows();
	}

	// values
	for (int row = 0; row < static_cast<int>(m_order.size()); ++row)
	{
		const auto& stat = m_stats[m_order[row]];
		auto setCell = [this, row](int column, const QString& text, const QColor& color) {
			auto item = m_table->item(row, column);
			if (item == nullptr)
			{
				item = new QTableWidgetItem;
				item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
				m_table->setItem(row, column, item);
			}
			item->setText(text);
			item->setForeground(color);
		};
		setCell(1, QString("%1 %").arg(stat.load, 0, 'f', 1), loadColor(stat.load));
		setCell(2, QString("%1 %").arg(stat.peak, 0, 'f', 1), loadColor(stat.peak));
	}

	// suggestion
	const bool playing = Engine::getSong()->isPlaying();
	const Track* top = m_order.empty() ? nullptr : m_order.front();
	const double topLoad = top ? m_stats[top].load : 0;
	QString hint;
	if (!playing && topLoad < 0.5)
	{
		hint = tr("Starte die Wiedergabe: gemessen wird nur, was gerade gerechnet wird.");
	}
	else if (top != nullptr && topLoad >= 10)
	{
		hint = tr("\xe2\x80\x9e%1\xe2\x80\x9c braucht am meisten (%2 %). Tipp: erst Bounce (Klang als Audio behalten), "
			"dann Einfrieren \xe2\x80\x93 das spart diese CPU komplett.").arg(top->name()).arg(topLoad, 0, 'f', 1);
	}
	else
	{
		hint = tr("Keine Spur braucht gerade viel CPU.");
	}
	if (m_hint->text() != hint) { m_hint->setText(hint); }
}


void CpuTopDialog::rebuildRows()
{
	m_table->setRowCount(0);
	m_table->setRowCount(static_cast<int>(m_order.size()));
	for (int row = 0; row < static_cast<int>(m_order.size()); ++row)
	{
		auto track = const_cast<Track*>(m_order[row]);
		QString name = track->name();
		if (track->type() == Track::Type::Group) { name = tr("%1  (Gruppe)").arg(name); }
		if (track->isFrozen()) { name += tr("  [eingefroren]"); }
		auto nameItem = new QTableWidgetItem(name);
		if (track->color()) { nameItem->setIcon([&] {
			QPixmap swatch(10, 10);
			swatch.fill(*track->color());
			return QIcon(swatch);
		}()); }
		m_table->setItem(row, 0, nameItem);

		auto actions = new QWidget;
		auto actionLayout = new QHBoxLayout(actions);
		actionLayout->setContentsMargins(2, 0, 2, 0);
		actionLayout->setSpacing(4);
		const QPointer<Track> guard(track);
		if (track->type() != Track::Type::Group)
		{
			auto bounce = new QPushButton(tr("Bounce"), actions);
			bounce->setToolTip(tr("Spur als Audio rendern (neue Sample-Spur darunter)"));
			connect(bounce, &QPushButton::clicked, this, [guard] {
				if (guard) { getGUI()->mainWindow()->bounceTrack(guard); }
			});
			actionLayout->addWidget(bounce);

			auto freeze = new QPushButton(track->isFrozen() ? tr("Auftauen") : tr("Einfrieren"), actions);
			freeze->setToolTip(tr("Einfrieren schaltet Instrument und Effekte ab (die Spur ist dann stumm)."));
			connect(freeze, &QPushButton::clicked, this, [this, guard] {
				if (!guard) { return; }
				if (guard->isFrozen()) { getGUI()->mainWindow()->unfreezeTrack(guard); }
				else { getGUI()->mainWindow()->freezeTrack(guard); }
				// not directly: this button is deleted by the rebuild
				QTimer::singleShot(0, this, &CpuTopDialog::rebuildRows);
			});
			actionLayout->addWidget(freeze);
		}
		m_table->setCellWidget(row, 3, actions);
	}
}

} // namespace lmms::gui
