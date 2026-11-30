/*
 * CpuTopDialog.h - live list of the tracks sorted by CPU load (custom)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_GUI_CPU_TOP_DIALOG_H
#define LMMS_GUI_CPU_TOP_DIALOG_H

#include <cstdint>
#include <map>

#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

class QLabel;
class QTableWidget;

namespace lmms
{
class Track;
}

namespace lmms::gui
{

//! "CPU-Spitzenreiter": tracks sorted by their CPU load (instrument, track FX and the effects of the
//! track's own mixer channel), with buttons to bounce or freeze the expensive ones
class CpuTopDialog : public QDialog
{
public:
	static void showDialog(QWidget* parent);

private:
	explicit CpuTopDialog(QWidget* parent);
	void tick();
	void rebuildRows();

	struct Stat
	{
		QPointer<Track> track;
		std::int64_t lastTotal = -1;
		double load = 0;  //!< smoothed, percent of one core
		double peak = 0;
	};

	QLabel* m_hint;
	QTableWidget* m_table;
	QTimer m_timer;
	QElapsedTimer m_clock;
	std::map<const Track*, Stat> m_stats;
	std::vector<const Track*> m_order; //!< tracks in the shown row order

	static QPointer<CpuTopDialog> s_instance;
};

} // namespace lmms::gui

#endif // LMMS_GUI_CPU_TOP_DIALOG_H
