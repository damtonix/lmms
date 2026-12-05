/*
 * MidiTriggerDialog.h - Custom (PtH-LMMS): assign / manage MIDI triggers (CC toggles for mute buttons)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_GUI_MIDI_TRIGGER_DIALOG_H
#define LMMS_GUI_MIDI_TRIGGER_DIALOG_H

#include <QDialog>
#include <QLineEdit>
#include <QPointer>
#include <QSpinBox>

#include "AutomatableModel.h"

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace lmms::gui
{

//! Assigns a MIDI trigger to one mute button (manual input or MIDI learn)
class MidiTriggerDialog : public QDialog
{
	Q_OBJECT
public:
	MidiTriggerDialog(QWidget* parent, BoolModel* target);
	~MidiTriggerDialog() override;

	//! Opens the dialog for a target; asks first when the target has a controller connection
	static void execFor(QWidget* parent, BoolModel* target);

	//! Fills a combo box with "all devices" + the MIDI inputs, selects `current`
	static void fillDeviceCombo(QComboBox* combo, const QString& current);

	//! Custom: keyboard keys (0-9, A-Z) toggle their targets; installed once on the application
	static void installKeyHandler();

private:
	void setLearning(bool learning);
	void learned(int channel, int controller, const QString& device);
	void apply();

	QPointer<BoolModel> m_target;
	QSpinBox* m_channel;
	QSpinBox* m_controller;
	class MidiTriggerKeyBox* m_key;
	QComboBox* m_device;
	QPushButton* m_learnButton;
	QLabel* m_status;
};



//! Overview of all MIDI triggers of the project: view, change, learn again, delete
class MidiTriggerManagerDialog : public QDialog
{
	Q_OBJECT
public:
	static void showDialog(QWidget* parent);

private:
	explicit MidiTriggerManagerDialog(QWidget* parent);
	~MidiTriggerManagerDialog() override;

	void rebuild();
	void learnFor(int id);
	void learned(int channel, int controller, const QString& device);
	void stopLearning();

	QTableWidget* m_table;
	QLabel* m_status;
	int m_learningId = 0;

	static QPointer<MidiTriggerManagerDialog> s_instance;
};



//! Compact CC field for a mute button (mixer strip): shows the trigger's CC and sets it directly.
//! "CC" = no trigger; a number creates / changes the trigger (channel and device stay), empty removes it.
class MidiTriggerCcBox : public QSpinBox
{
	Q_OBJECT
public:
	MidiTriggerCcBox(BoolModel* target, QWidget* parent);

protected:
	void wheelEvent(QWheelEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;

private:
	void refresh();
	void commit(int value);

	QPointer<BoolModel> m_target;
};



//! Key field ("KEY"): click it, press 0-9 / A-Z to assign, Backspace / Delete to clear, Esc to cancel.
//! Bound to a target it writes the trigger map directly, without a target it only holds the key (dialog).
class MidiTriggerKeyBox : public QLineEdit
{
	Q_OBJECT
public:
	MidiTriggerKeyBox(BoolModel* target, QWidget* parent, bool compact);

	int key() const { return m_key; }
	void setKey(int key);

protected:
	bool event(QEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void focusInEvent(QFocusEvent* event) override;
	void focusOutEvent(QFocusEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;

private:
	void refresh();
	void assign(int key);

	QPointer<BoolModel> m_target;
	int m_key = 0;
	bool m_compact;
};

} // namespace lmms::gui

#endif // LMMS_GUI_MIDI_TRIGGER_DIALOG_H
