/*
 * MixerChannelLink.cpp - Custom (PtH-LMMS): coupled ("entangled") mixer channels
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

#include "MixerChannelLink.h"

#include <QCoreApplication>
#include <QDomDocument>
#include <QHash>
#include <QTimer>

#include <algorithm>

#include "AudioBusHandle.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "MixerTrackSync.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms::gui
{

namespace
{

//! All controls of an effect (its own switches + the plugin's knobs), in creation order
std::vector<AutomatableModel*> controlsOf(Effect* effect)
{
	const auto list = effect->findChildren<AutomatableModel*>();
	return std::vector<AutomatableModel*>(list.begin(), list.end());
}

MixerChannel* channelAt(int index)
{
	Mixer* mx = Engine::mixer();
	return index >= 0 && index < static_cast<int>(mx->numChannels()) ? mx->mixerChannel(index) : nullptr;
}

} // namespace




MixerChannelLink* MixerChannelLink::instance()
{
	static auto* s_instance = new MixerChannelLink;
	return s_instance;
}




MixerChannelLink::MixerChannelLink() :
	QObject(qApp)
{
	// after loading, the saved groups are linked again (links themselves are not saved by LMMS)
	connect(Engine::getSong(), &Song::projectLoaded, this, [this] { QTimer::singleShot(0, this, &MixerChannelLink::relinkAll); });
	// a send added/removed in a coupled channel: the partners follow (after the change is complete)
	connect(Engine::mixer(), &Mixer::sendsChanged, this, [this](int from) {
		if (m_syncing || Engine::getSong()->isLoadingProject()) { return; }
		const MixerChannel* ch = channelAt(from);
		if (ch == nullptr || ch->m_linkGroup <= 0) { return; }
		QTimer::singleShot(0, this, [this, from] { syncGroupFrom(channelAt(from)); });
	}, Qt::DirectConnection); // direct: changes made by the sync itself (m_syncing) do not echo back
}




QColor MixerChannelLink::groupColor(int group)
{
	static const QColor colors[] = {QColor(80, 200, 255), QColor(255, 150, 60), QColor(170, 120, 255),
		QColor(90, 220, 120), QColor(255, 90, 150), QColor(240, 220, 70)};
	return group <= 0 ? QColor() : colors[(group - 1) % 6];
}




std::vector<int> MixerChannelLink::partners(int channel)
{
	std::vector<int> result;
	const MixerChannel* ch = channelAt(channel);
	if (ch == nullptr || ch->m_linkGroup <= 0) { return result; }
	Mixer* mx = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
	{
		if (i != channel && mx->mixerChannel(i)->m_linkGroup == ch->m_linkGroup) { result.push_back(i); }
	}
	return result;
}




QString MixerChannelLink::signature(const MixerChannel* channel)
{
	QStringList parts;
	for (const Effect* e : const_cast<MixerChannel*>(channel)->m_fxChain.effects()) { parts << e->displayName(); }
	return parts.join('\n');
}




void MixerChannelLink::link(int channel, int with)
{
	MixerChannel* a = channelAt(channel);
	MixerChannel* b = channelAt(with);
	if (a == nullptr || b == nullptr || a == b) { return; }

	if (b->m_linkGroup <= 0)
	{
		int maxGroup = 0;
		Mixer* mx = Engine::mixer();
		for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i) { maxGroup = std::max(maxGroup, mx->mixerChannel(i)->m_linkGroup); }
		b->m_linkGroup = maxGroup + 1;
	}
	if (a->m_linkGroup > 0 && a->m_linkGroup != b->m_linkGroup) { unlink(channel); }
	a->m_linkGroup = b->m_linkGroup;

	syncGroupFrom(b); // `a` takes over the effects of `b`
	watchChannels();
	Engine::getSong()->setModified();
	emit linksChanged();
}




void MixerChannelLink::unlink(int channel)
{
	MixerChannel* ch = channelAt(channel);
	if (ch == nullptr || ch->m_linkGroup <= 0) { return; }
	const int group = ch->m_linkGroup;

	// cut the model links of this channel (its effects stay as they are)
	ch->m_volumeModel.unlink();
	ch->m_fxChain.enabledModel()->unlink();
	for (Effect* e : ch->m_fxChain.effects())
	{
		for (AutomatableModel* m : controlsOf(e)) { m->unlink(); }
	}
	ch->m_linkGroup = 0;

	// a group of one is no group
	const auto rest = [group] {
		std::vector<MixerChannel*> r;
		Mixer* mx = Engine::mixer();
		for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
		{
			if (mx->mixerChannel(i)->m_linkGroup == group) { r.push_back(mx->mixerChannel(i)); }
		}
		return r;
	}();
	if (rest.size() == 1) { rest.front()->m_linkGroup = 0; }

	Engine::getSong()->setModified();
	emit linksChanged();
}




void MixerChannelLink::linkModels(MixerChannel* source, MixerChannel* target)
{
	target->m_volumeModel.linkToModel(&source->m_volumeModel);
	target->m_fxChain.enabledModel()->linkToModel(source->m_fxChain.enabledModel());

	const auto& srcFx = source->m_fxChain.effects();
	const auto& dstFx = target->m_fxChain.effects();
	for (std::size_t i = 0; i < std::min(srcFx.size(), dstFx.size()); ++i)
	{
		// pair the controls by name (and occurrence of that name): robust against a different creation order
		QHash<QString, std::vector<AutomatableModel*>> byName;
		for (AutomatableModel* m : controlsOf(srcFx[i])) { byName[m->displayName()].push_back(m); }
		QHash<QString, int> used;
		for (AutomatableModel* m : controlsOf(dstFx[i]))
		{
			const auto it = byName.find(m->displayName());
			if (it == byName.end()) { continue; }
			const int n = used[m->displayName()]++;
			if (n < static_cast<int>(it->size())) { m->linkToModel((*it)[n]); }
		}
	}
}




void MixerChannelLink::syncSends(MixerChannel* source, MixerChannel* target)
{
	Mixer* mx = Engine::mixer();
	const int t = target->index();

	// the fixed bus send of a track channel (to its group bus or master) belongs to MixerTrackSync: never removed
	int fixedBus = -1;
	if (target->isTrackChannel())
	{
		fixedBus = target->m_busOwnerUid.isEmpty() ? 0 : mx->channelOwnedBy(target->m_busOwnerUid);
	}

	// the sends of the source, as far as the target may have them
	std::vector<std::pair<int, FloatModel*>> wanted;
	for (MixerRoute* route : source->m_sends)
	{
		MixerChannel* receiver = route->receiver();
		const int r = receiver->index();
		if (r == t || receiver->m_linkGroup == target->m_linkGroup) { continue; } // no send into the own group
		if (!MixerTrackSync::sendAllowed(target, receiver)) { continue; }
		wanted.emplace_back(r, route->amount());
	}

	// remove what the source does not have
	const auto existing = target->m_sends;
	for (MixerRoute* route : existing)
	{
		const int r = route->receiverIndex();
		if (r == fixedBus) { continue; }
		// a receiver the source may not send to says nothing about this send (e.g. another group's bus)
		if (route->receiver()->m_linkGroup == source->m_linkGroup || !MixerTrackSync::sendAllowed(source, route->receiver()))
		{
			continue;
		}
		if (std::ranges::none_of(wanted, [r](const auto& w) { return w.first == r; })) { mx->deleteChannelSend(route); }
	}
	// add the missing ones and couple the amounts
	for (const auto& [r, amount] : wanted)
	{
		FloatModel* send = mx->channelSendModel(t, r);
		if (send == nullptr && !mx->isInfiniteLoop(t, r))
		{
			if (MixerRoute* route = mx->createChannelSend(t, r, amount->value())) { send = route->amount(); }
		}
		if (send != nullptr) { send->linkToModel(amount); }
	}
}




void MixerChannelLink::syncGroupFrom(MixerChannel* source)
{
	if (m_syncing || source == nullptr || source->m_linkGroup <= 0) { return; }
	m_syncing = true;

	const QString sig = signature(source);
	QDomDocument doc;
	QDomElement root;
	Mixer* mx = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
	{
		MixerChannel* other = mx->mixerChannel(i);
		if (other == source || other->m_linkGroup != source->m_linkGroup) { continue; }

		if (signature(other) != sig)
		{
			// different effects: copy the whole chain (new plugin instances with the same settings)
			if (root.isNull())
			{
				root = doc.createElement("chain");
				doc.appendChild(root);
				source->m_fxChain.saveState(doc, root);
			}
			other->m_fxChain.clear();
			other->m_fxChain.restoreState(root.firstChildElement());
		}
		linkModels(source, other);
		syncSends(source, other);
	}

	m_syncing = false;
}




void MixerChannelLink::chainChanged()
{
	auto chain = qobject_cast<EffectChain*>(sender());
	if (chain == nullptr || m_syncing) { return; }
	Mixer* mx = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
	{
		MixerChannel* ch = mx->mixerChannel(i);
		if (&ch->m_fxChain != chain) { continue; }
		if (ch->m_linkGroup <= 0) { return; }
		// after the change is complete (an added effect is set up right after appendEffect)
		const int index = i;
		QTimer::singleShot(0, this, [this, index] { syncGroupFrom(channelAt(index)); });
		return;
	}
}




void MixerChannelLink::watchChannels()
{
	Mixer* mx = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
	{
		EffectChain* chain = &mx->mixerChannel(i)->m_fxChain;
		connect(chain, &EffectChain::dataChanged, this, &MixerChannelLink::chainChanged, Qt::UniqueConnection);
		connect(chain, &EffectChain::orderChanged, this, &MixerChannelLink::chainChanged, Qt::UniqueConnection);
	}
}




void MixerChannelLink::relinkAll()
{
	watchChannels();
	Mixer* mx = Engine::mixer();
	std::vector<int> done;
	for (int i = 0; i < static_cast<int>(mx->numChannels()); ++i)
	{
		MixerChannel* ch = mx->mixerChannel(i);
		if (ch->m_linkGroup <= 0 || std::ranges::find(done, ch->m_linkGroup) != done.end()) { continue; }
		done.push_back(ch->m_linkGroup);
		if (partners(i).empty()) { ch->m_linkGroup = 0; continue; } // partner gone
		syncGroupFrom(ch); // the saved chains are equal: this only links the models
	}
	emit linksChanged();
}




EffectChain* MixerChannelLink::effectsForTrack(Track* track)
{
	EffectChain* own = nullptr;
	if (auto it = dynamic_cast<InstrumentTrack*>(track)) { own = it->audioBusHandle()->effects(); }
	else if (auto st = dynamic_cast<SampleTrack*>(track)) { own = st->audioBusHandle()->effects(); }
	if (Engine::getSong()->legacyMixer()) { return own; }
	Mixer* mx = Engine::mixer();
	for (int i = 1; i < static_cast<int>(mx->numChannels()); ++i)
	{
		if (mx->mixerChannel(i)->m_ownerUid == track->uid()) { return &mx->mixerChannel(i)->m_fxChain; }
	}
	return own;
}


} // namespace lmms::gui
