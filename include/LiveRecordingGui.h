/*
 * LiveRecordingGui.h - Custom (PtH-LMMS), EXPERIMENTAL: arm button for sample tracks, start/stop of the
 *                      live recording and the clips created from it (see LiveRecorder.h)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_GUI_LIVE_RECORDING_GUI_H
#define LMMS_GUI_LIVE_RECORDING_GUI_H

#include <QObject>
#include <QPointer>

#include "SampleTrack.h"

class QToolButton;
class QWidget;

namespace lmms::gui
{

class LiveRecordingGui : public QObject
{
	Q_OBJECT
public:
	static LiveRecordingGui* instance();

	//! the small record-arm button in the header of a sample track
	static QToolButton* createArmButton(SampleTrack* track, QWidget* parent);

	//! called by the record button of the song editor: false = do not start playing
	bool startRecording();

	SampleTrack* armedTrack() const { return m_armed; }
	void setArmed(SampleTrack* track);

signals:
	void armedChanged();

private:
	LiveRecordingGui();
	void playbackStateChanged();
	void finishRecording();
	void showOptionsMenu(QWidget* button);

	QPointer<SampleTrack> m_armed;
};

} // namespace lmms::gui

#endif // LMMS_GUI_LIVE_RECORDING_GUI_H
