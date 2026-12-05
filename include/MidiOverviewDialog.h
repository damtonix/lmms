/*
 * MidiOverviewDialog.h - Custom (PtH-LMMS): overview of all MIDI and CC connections of the project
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

#ifndef LMMS_GUI_MIDI_OVERVIEW_DIALOG_H
#define LMMS_GUI_MIDI_OVERVIEW_DIALOG_H

#include <QDialog>
#include <QPointer>

class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace lmms::gui
{

/**
 * One window that lists everything MIDI related of the project:
 *  - instrument tracks: MIDI input / output (devices, channel)
 *  - controller connections (knob/fader/button <- MIDI CC or LFO/peak controller)
 *  - MIDI triggers (CC pad toggles a mute button)
 * Connections and triggers can be removed here; triggers can be edited.
 */
class MidiOverviewDialog : public QDialog
{
	Q_OBJECT
public:
	static void showDialog(QWidget* parent);

protected:
	void changeEvent(QEvent* event) override;

private:
	explicit MidiOverviewDialog(QWidget* parent);

	void rebuild();
	void scheduleRebuild();
	void updateButtons();
	void removeSelected();
	void editSelected();

	QTreeWidget* m_tree;
	QLabel* m_summary;
	QPushButton* m_removeButton;
	QPushButton* m_editButton;
	bool m_rebuildPending = false;

	static QPointer<MidiOverviewDialog> s_instance;
};

} // namespace lmms::gui

#endif // LMMS_GUI_MIDI_OVERVIEW_DIALOG_H
