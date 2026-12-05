/*
 * MuteRecorder.h - Custom (PtH-LMMS): record live mute changes of instrument mixer channels as automation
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

#ifndef LMMS_GUI_MUTE_RECORDER_H
#define LMMS_GUI_MUTE_RECORDER_H

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <vector>

namespace lmms
{

class AutomationClip;
class AutomationTrack;
class BoolModel;
class InstrumentTrack;
class MixerChannel;

namespace gui
{

/**
 * Armed + song playing: the first mute change of an instrument mixer channel (click, MIDI/key trigger, solo)
 * creates or reuses the automation track "<instrument> Mute" right below the instrument and its clip, and
 * switches that clip to recording. From then on LMMS' automation recording writes the mute state every period
 * ("latch": channels that are not touched keep playing their automation back). Stopping ends the take.
 */
class MuteRecorder : public QObject
{
	Q_OBJECT
public:
	static MuteRecorder* instance();

	bool isArmed() const { return m_armed; }
	void setArmed(bool armed);

signals:
	void armedChanged(bool armed);

private:
	MuteRecorder();

	void connectChannels();
	void muteChanged();
	void playbackChanged();
	void finishTake();
	void extendClips();

	InstrumentTrack* ownerInstrument(const MixerChannel* channel) const;
	AutomationTrack* automationTrackFor(InstrumentTrack* instrument, BoolModel* mute);
	AutomationClip* clipFor(AutomationTrack* track, BoolModel* mute, bool& created);

	bool m_armed = false;
	std::vector<QPointer<AutomationClip>> m_recording;
	QTimer m_extendTimer;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_GUI_MUTE_RECORDER_H
