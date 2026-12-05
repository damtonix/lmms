/*
 * MixerChannelLink.h - Custom (PtH-LMMS): coupled ("entangled") mixer channels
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

#ifndef LMMS_GUI_MIXER_CHANNEL_LINK_H
#define LMMS_GUI_MIXER_CHANNEL_LINK_H

#include <QColor>
#include <QObject>
#include <QString>

#include <vector>

namespace lmms
{

class EffectChain;
class MixerChannel;
class Track;

namespace gui
{

/**
 * Channels with the same MixerChannel::m_linkGroup are coupled: adding, removing or moving an effect in one
 * channel does the same in the others (the chain is copied), and every control of the effects, the chain's
 * on/off switch, the fader and the send amounts are linked models (the sends themselves are copied, except a
 * track channel's fixed bus send) (LMMS "linked controls"), so turning a knob turns it everywhere.
 * Mute, solo, name and color stay per channel.
 */
class MixerChannelLink : public QObject
{
	Q_OBJECT
public:
	static MixerChannelLink* instance();

	//! Couples `channel` to `with`: `channel` takes over the effects and fader of `with`
	void link(int channel, int with);
	//! Takes `channel` out of its group (it keeps its current effects)
	void unlink(int channel);

	//! The other channels of the group (indices)
	static std::vector<int> partners(int channel);
	static QColor groupColor(int group);

	//! (Re)links everything, e.g. after loading a project
	void relinkAll();

	//! Custom: the effects a track's FX tab shows: the chain of its own mixer channel (or its own chain)
	static EffectChain* effectsForTrack(Track* track);

signals:
	void linksChanged();

private:
	MixerChannelLink();

	void watchChannels();
	void chainChanged();
	void syncGroupFrom(MixerChannel* source);
	static void linkModels(MixerChannel* source, MixerChannel* target);
	static void syncSends(MixerChannel* source, MixerChannel* target);
	static QString signature(const MixerChannel* channel);

	bool m_syncing = false;
};

} // namespace gui
} // namespace lmms

#endif // LMMS_GUI_MIXER_CHANNEL_LINK_H
