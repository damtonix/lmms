/*
 * MidiTriggerMap.h - Custom (PtH-LMMS): MIDI CC messages as toggles for mute buttons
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

#ifndef LMMS_MIDI_TRIGGER_MAP_H
#define LMMS_MIDI_TRIGGER_MAP_H

#include <QPointer>
#include <QSet>
#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "AutomatableModel.h"
#include "MidiEventProcessor.h"
#include "lmms_export.h"

class QDomDocument;
class QDomElement;

namespace lmms
{

class MidiPort;


/**
 * Maps (MIDI channel, CC number) to a mute button. Every change of the CC between 0 and > 0 is one
 * press and toggles the target (toggle pads send 127 / 0 on alternate presses); the quick 0 a
 * momentary pad sends on release is ignored. Key triggers (keyboard) toggle as well.
 *
 * Unlike a controller connection the target is not controlled permanently: a trigger does exactly
 * what a mouse click does, so the button stays usable by hand, by solo and by automation.
 *
 * MIDI events arrive in the MIDI thread; the toggle is queued into the GUI thread.
 */
class LMMS_EXPORT MidiTriggerMap : public Model, public MidiEventProcessor
{
	Q_OBJECT
public:
	enum class TargetKind
	{
		SongTrackMute,
		PatternTrackMute,
		MixerChannelMute
	};

	struct Entry
	{
		int id = 0;
		int channel = 0; //!< 1..16, 0 = any channel
		int controller = 0; //!< 0..127, -1 = no CC (key only)
		int key = 0; //!< Custom: computer keyboard key (Qt::Key_0..9, Key_A..Z), 0 = none
		QString device; //!< source device, empty = all devices
		QPointer<BoolModel> target;
	};

	static MidiTriggerMap* instance();

	//! Where a mute model lives (kind + index), nullopt if it is no supported mute model
	static std::optional<std::pair<TargetKind, int>> locate(const BoolModel* model);
	static bool isSupportedTarget(const BoolModel* model) { return locate(model).has_value(); }
	//! Human readable name of the target ("Bass (Spur)", "Mixer 3: Drums")
	static QString targetName(const BoolModel* model);

	std::vector<Entry> entries() const;
	std::optional<Entry> entryFor(const BoolModel* model) const;
	//! Adds or replaces the trigger of a target
	void setTrigger(BoolModel* target, int channel, int controller, const QString& device);
	//! Sets / clears (key = 0) the keyboard key of a target; an entry without CC and key is removed
	void setKey(BoolModel* target, int key);
	//! Clears only the CC of a target (keeps a key); an entry without CC and key is removed
	void clearController(BoolModel* target);
	//! GUI thread: toggles all targets with this key, returns whether any key matched
	bool triggerKey(int key);
	static bool isSupportedKey(int key);
	//! Custom: the GUI decides per fired MIDI trigger whether it selects the target (Ctrl held, clip
	//! variants) instead of toggling it; returns true when it took the trigger
	void setSelectHandler(std::function<bool(BoolModel*)> handler) { m_selectHandler = std::move(handler); }
	static QString keyName(int key);
	void removeTrigger(const BoolModel* target);
	void removeEntry(int id);
	void clear();

	//! Text for tooltips: "MIDI-Trigger: Kanal 1, CC 20"
	static QString describe(const Entry& entry);

	//! Appends a <miditriggers> element (only when there are entries)
	void saveState(QDomDocument& doc, QDomElement& parent);
	//! Restores from <miditriggers>; tracks and mixer channels must already be loaded
	void restoreState(const QDomElement& element);
	static QString nodeName() { return "miditriggers"; }

	void processInEvent(const MidiEvent& event, const TimePos& time = TimePos(), f_cnt_t offset = 0) override;
	void processOutEvent(const MidiEvent&, const TimePos& = TimePos(), f_cnt_t = 0) override {}

	//! Learn mode: every CC (pressed, value > 0) is reported via ccReceived instead of firing triggers
	void setLearning(bool learning) { m_learning = learning; }

	//! Custom: keyboard key triggers on/off (temporarily, e.g. while typing a lot; not saved)
	bool keyTriggersEnabled() const { return m_keysEnabled; }
	void setKeyTriggersEnabled(bool enabled)
	{
		if (m_keysEnabled == enabled) { return; }
		m_keysEnabled = enabled;
		emit keyTriggersEnabledChanged(enabled);
	}

signals:
	void entriesChanged();
	void ccReceived(int channel, int controller, const QString& device);
	void keyTriggersEnabledChanged(bool enabled);

private:
	MidiTriggerMap();
	~MidiTriggerMap() override;

	void subscribeAllPorts();
	void toggle(int id);
	void removeTarget(QObject* target);
	void watch(BoolModel* target);

	mutable std::mutex m_mutex;
	std::vector<Entry> m_entries;
	int m_nextId = 1;
	bool m_restoring = false;
	std::array<unsigned char, 16 * 128> m_lastValues{};
	std::array<std::int64_t, 16 * 128> m_pressTimes{}; //!< Custom: ms of the last 0 -> >0 change
	std::array<bool, 16 * 128> m_momentary{}; //!< Custom: CC seen as momentary pad (sends 0 on release)
	std::atomic<bool> m_learning{false};
	bool m_keysEnabled = true;
	bool m_inToggle = false; //!< Custom: for the log (change made by a trigger)
	QSet<const QObject*> m_logWatched; //!< Custom: mute buttons whose changes are logged
	std::unique_ptr<MidiPort> m_port;
	std::function<bool(BoolModel*)> m_selectHandler;
};


} // namespace lmms

#endif // LMMS_MIDI_TRIGGER_MAP_H
