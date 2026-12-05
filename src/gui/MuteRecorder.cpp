/*
 * MuteRecorder.cpp - Custom (PtH-LMMS): record live mute changes of instrument mixer channels as automation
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

#include "MuteRecorder.h"

#include <QCoreApplication>
#include <QThread>

#include <algorithm>

#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Song.h"
#include "SongEditor.h"
#include "TextFloat.h"
#include "TrackContainerView.h"
#include "TrackView.h"
#include "embed.h"

namespace lmms::gui
{

namespace
{

QString muteTrackName(const InstrumentTrack* instrument)
{
	return MuteRecorder::tr("%1 Mute").arg(instrument->name());
}

bool clipTargets(const AutomationClip* clip, const BoolModel* mute)
{
	const auto& objects = clip->objects();
	return std::ranges::any_of(objects, [mute](const auto& o) { return o == mute; });
}

} // namespace




MuteRecorder* MuteRecorder::instance()
{
	static auto* s_instance = new MuteRecorder;
	return s_instance;
}




MuteRecorder::MuteRecorder() :
	QObject(qApp)
{
	connect(Engine::getSong(), &Song::playbackStateChanged, this, &MuteRecorder::playbackChanged);
	connect(Engine::getSong(), &Song::projectLoaded, this, [this] { m_recording.clear(); connectChannels(); });
	m_extendTimer.setInterval(500);
	connect(&m_extendTimer, &QTimer::timeout, this, &MuteRecorder::extendClips);
}




void MuteRecorder::setArmed(bool armed)
{
	if (armed == m_armed) { return; }
	m_armed = armed;
	if (armed) { connectChannels(); }
	else { finishTake(); }
	emit armedChanged(armed);
	TextFloat::displayMessage(tr("Mute-Aufnahme"),
		armed ? tr("An: Mute-\xc3\x84nderungen der Instrument-Mixer-Kan\xc3\xa4le werden w\xc3\xa4hrend der Wiedergabe "
				"als Automation aufgenommen.")
			: tr("Aus."),
		embed::getIconPixmap("record"), 2500);
}




void MuteRecorder::connectChannels()
{
	if (!m_armed) { return; }
	Mixer* mixer = Engine::mixer();
	for (int i = 1; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		connect(&mixer->mixerChannel(i)->m_muteModel, &BoolModel::dataChanged, this, &MuteRecorder::muteChanged,
			static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::UniqueConnection));
	}
}




InstrumentTrack* MuteRecorder::ownerInstrument(const MixerChannel* channel) const
{
	if (!channel->isTrackChannel()) { return nullptr; }
	for (Track* track : Engine::getSong()->tracks())
	{
		if (track->uid() == channel->m_ownerUid) { return dynamic_cast<InstrumentTrack*>(track); }
	}
	return nullptr;
}




void MuteRecorder::muteChanged()
{
	// automation playback changes the value in the audio thread: only the user's changes are recorded
	if (QThread::currentThread() != qApp->thread()) { return; }
	Song* song = Engine::getSong();
	if (!m_armed || !song->isPlaying() || song->playMode() != Song::PlayMode::Song) { return; }

	auto mute = qobject_cast<BoolModel*>(sender());
	if (mute == nullptr) { return; }
	MixerChannel* channel = nullptr;
	Mixer* mixer = Engine::mixer();
	for (int i = 1; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		if (&mixer->mixerChannel(i)->m_muteModel == mute) { channel = mixer->mixerChannel(i); }
	}
	if (channel == nullptr) { return; }
	InstrumentTrack* instrument = ownerInstrument(channel);
	if (instrument == nullptr) { return; } // only instrument mixer channels

	// already recording this channel in this take: LMMS' automation recording writes every period
	if (std::ranges::any_of(m_recording, [mute](const auto& c) { return c && clipTargets(c, mute); })) { return; }

	AutomationTrack* track = automationTrackFor(instrument, mute);
	if (track == nullptr) { return; }
	bool created = false;
	AutomationClip* clip = clipFor(track, mute, created);
	if (clip == nullptr) { return; }

	const float now = mute->value() ? 1.f : 0.f;
	const TimePos pos = song->getPlayPos(Song::PlayMode::Song) - clip->startPosition();
	if (created) { clip->putValue(TimePos(0), 1.f - now, false); } // state before the first change
	clip->putValue(pos, now, false);
	clip->setRecording(true);
	m_recording.emplace_back(clip);
	m_extendTimer.start();

	TextFloat::displayMessage(tr("Mute-Aufnahme"), tr("Nehme \"%1\" auf.").arg(track->name()),
		embed::getIconPixmap("record"), 1500);
}




AutomationTrack* MuteRecorder::automationTrackFor(InstrumentTrack* instrument, BoolModel* mute)
{
	Song* song = Engine::getSong();
	// reuse the track that already automates this mute button
	for (Track* t : song->tracks())
	{
		auto automation = dynamic_cast<AutomationTrack*>(t);
		if (automation == nullptr) { continue; }
		for (Clip* c : automation->getClips())
		{
			if (auto clip = dynamic_cast<AutomationClip*>(c); clip && clipTargets(clip, mute)) { return automation; }
		}
	}

	auto songEditor = getGUI()->songEditor();
	if (songEditor == nullptr || songEditor->m_editor == nullptr) { return nullptr; }
	auto tcv = songEditor->m_editor;
	auto track = static_cast<AutomationTrack*>(Track::create(Track::Type::Automation, song));
	auto view = tcv->createTrackView(track);
	track->setName(muteTrackName(instrument));

	// a sibling of the instrument (same group), right below it and its child tracks / earlier recordings
	track->setGroupId(instrument->groupId());
	const auto isBelow = [instrument](const Track* t) {
		for (auto parent = t->parentTrack(); parent != nullptr; parent = parent->parentTrack())
		{
			if (parent == instrument) { return true; }
		}
		return false;
	};
	const QString recName = instrument->name() + " Rec";
	const auto isRecTrack = [&recName](const Track* t) { return t->name() == recName || t->name().startsWith(recName + " "); };
	const auto& views = tcv->trackViews();
	int target = -1;
	for (int i = 0; i < views.size(); ++i)
	{
		if (views[i]->getTrack() == instrument) { target = i + 1; }
		else if (target == i && views[i]->getTrack() != track
			&& (isBelow(views[i]->getTrack()) || isRecTrack(views[i]->getTrack()))) { target = i + 1; }
	}
	if (view != nullptr && target >= 0)
	{
		for (int j = views.indexOf(view); j > target; --j) { tcv->moveTrackView(view, j - 1); }
	}
	tcv->realignTracks();
	return track;
}




AutomationClip* MuteRecorder::clipFor(AutomationTrack* track, BoolModel* mute, bool& created)
{
	const TimePos pos = Engine::getSong()->getPlayPos(Song::PlayMode::Song);
	for (Clip* c : track->getClips())
	{
		auto clip = dynamic_cast<AutomationClip*>(c);
		if (clip && clipTargets(clip, mute) && clip->startPosition() <= pos && pos < clip->endPosition()) { return clip; }
	}

	// one clip from the song start that covers the whole song (it grows while recording)
	created = true;
	auto clip = dynamic_cast<AutomationClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr) { return nullptr; }
	clip->addObject(mute);
	clip->setProgressionType(AutomationClip::ProgressionType::Discrete);
	clip->setAutoResize(false);
	const tick_t bar = TimePos::ticksPerBar();
	const tick_t songEnd = static_cast<tick_t>(Engine::getSong()->length()) * bar;
	clip->changeLength(std::max(songEnd, (pos.getTicks() / bar + 4) * bar));
	return clip;
}




void MuteRecorder::extendClips()
{
	// the recording only writes inside the clip: grow it while the song plays past its end
	std::erase_if(m_recording, [](const auto& c) { return c.isNull(); });
	if (m_recording.empty()) { m_extendTimer.stop(); return; }
	const tick_t pos = Engine::getSong()->getPlayPos(Song::PlayMode::Song).getTicks();
	const tick_t bar = TimePos::ticksPerBar();
	for (const auto& clip : m_recording)
	{
		if (clip->endPosition().getTicks() < pos + 2 * bar)
		{
			clip->changeLength((pos + 4 * bar) / bar * bar - clip->startPosition().getTicks());
		}
	}
}




void MuteRecorder::playbackChanged()
{
	if (Engine::getSong()->isPlaying()) { connectChannels(); }
	else { finishTake(); }
}




void MuteRecorder::finishTake()
{
	m_extendTimer.stop();
	for (const auto& clip : m_recording)
	{
		if (clip) { clip->setRecording(false); } // plays back again
	}
	if (!m_recording.empty()) { Engine::getSong()->setModified(); }
	m_recording.clear();
}


} // namespace lmms::gui
