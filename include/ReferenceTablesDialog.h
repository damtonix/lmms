/*
 * ReferenceTablesDialog.h - Custom (PtH-LMMS): reference tables (note frequencies, note lengths in ms per BPM)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_GUI_REFERENCE_TABLES_DIALOG_H
#define LMMS_GUI_REFERENCE_TABLES_DIALOG_H

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class QTableWidget;
class QTabWidget;

namespace lmms::gui
{

class ReferenceTablesDialog : public QDialog
{
	Q_OBJECT
public:
	//! show the (single, non-modal) dialog
	static void showDialog(QWidget* parent);

protected:
	void showEvent(QShowEvent* event) override;

private:
	explicit ReferenceTablesDialog(QWidget* parent);
	void fillFrequencies();
	void fillTiming();
	void markCurrentTempo();
	void fillHarmonics();
	void noteSelectionChanged();
	void showHarmonicsFor(int note, int octave);
	double noteFrequency(int note, int octave) const;
	QString nearestNote(double hz, double* cents) const;
	static void copySelection(QTableWidget* table);
	static QTableWidget* createTable(QWidget* parent);

	QDoubleSpinBox* m_tuning;
	QTableWidget* m_frequencies;
	QTableWidget* m_timing;
	QTabWidget* m_tabs;
	QWidget* m_harmonicsPage;
	QComboBox* m_harmNote;
	QSpinBox* m_harmOctave;
	QDoubleSpinBox* m_harmHz;
	QSpinBox* m_harmCount;
	QLabel* m_harmInfo;
	QTableWidget* m_harmonics;
	bool m_hzFromNote = true;
	bool m_settingHz = false;
};

} // namespace lmms::gui

#endif // LMMS_GUI_REFERENCE_TABLES_DIALOG_H
