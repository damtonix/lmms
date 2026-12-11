/*
 * MidiTriggerMap.cpp - Custom (PtH-LMMS): MIDI CC presses and keys toggle mute buttons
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

#include "MidiTriggerMap.h"

#include <QDomDocument>
#include <QDateTime>
#include <QDir>
#include <QDomElement>
#include <QFile>
#include <QThread>
#include <QCoreApplication>
#include <QTimer>

#include <algorithm>
#include <chrono>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiEvent.h"
#include "MidiPort.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

namespace
{

constexpr unsigned char PressThreshold = 1; // any value > 0 counts as pressed (soft pad hits too)
constexpr unsigned char UnknownValue = 255; // no value seen yet on this (channel, CC)
// Custom: a 0 this soon after the press is the release of a momentary pad, not a second press
constexpr std::int64_t MomentaryReleaseMs = 350;

std::int64_t nowMs()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Custom: own diagnosis log logs/midi-trigger.log (previous run: midi-trigger-prev.log). Every MIDI
// event the trigger map receives, every decision and every change of a mute button with a trigger,
// so MIDI input and what the button actually did can be compared line by line.
std::mutex s_trigLogMutex;
QFile* s_trigLog = nullptr;
bool s_trigLogFailed = false;

void trigLog(const QString& text)
{
	const QString thread = QThread::currentThread() == QCoreApplication::instance()->thread() ? "GUI " : "MIDI";
	const QString line = QDateTime::currentDateTime().toString("HH:mm:ss.zzz") + " [" + thread + "] " + text + "\n";
	const auto lock = std::lock_guard{s_trigLogMutex};
	if (s_trigLog == nullptr && !s_trigLogFailed)
	{
		const QString dir = QDir(ConfigManager::inst()->workingDir()).filePath("logs");
		QDir().mkpath(dir);
		const QString path = QDir(dir).filePath("midi-trigger.log");
		const QString prev = QDir(dir).filePath("midi-trigger-prev.log");
		QFile::remove(prev);
		QFile::rename(path, prev);
		s_trigLog = new QFile(path); // never deleted (MIDI thread may log while shutting down)
		if (!s_trigLog->open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
		{
			delete s_trigLog;
			s_trigLog = nullptr;
			s_trigLogFailed = true;
			return;
		}
		s_trigLog->write(QString("PtH-LMMS MIDI-Trigger-Log, gestartet %1\n")
			.arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss")).toUtf8());
	}
	if (s_trigLog == nullptr) { return; }
	s_trigLog->write(line.toUtf8());
	s_trigLog->flush();
}

QString eventText(const MidiEvent& e)
{
	const int ch = e.channel() + 1;
	switch (e.type())
	{
	case MidiNoteOn: return QString("NoteOn  ch=%1 note=%2 vel=%3").arg(ch).arg(e.key()).arg(e.velocity());
	case MidiNoteOff: return QString("NoteOff ch=%1 note=%2 vel=%3").arg(ch).arg(e.key()).arg(e.velocity());
	case MidiControlChange:
		return QString("CC      ch=%1 cc=%2 wert=%3").arg(ch).arg(e.controllerNumber()).arg(e.controllerValue());
	case MidiProgramChange: return QString("Program ch=%1 nr=%2").arg(ch).arg(e.param(0));
	case MidiPitchBend: return QString("Pitch   ch=%1 wert=%2").arg(ch).arg(e.param(0));
	case MidiKeyPressure: return QString("PolyAT  ch=%1 note=%2 wert=%3").arg(ch).arg(e.key()).arg(e.param(1));
	case MidiChannelPressure: return QString("ChanAT  ch=%1 wert=%2").arg(ch).arg(e.param(0));
	default: return QString("Typ 0x%1 ch=%2").arg(static_cast<int>(e.type()), 2, 16, QChar('0')).arg(ch);
	}
}

const char* kindName(MidiTriggerMap::TargetKind kind)
{
	switch (kind)
	{
		case MidiTriggerMap::TargetKind::SongTrackMute: return "songtrackmute";
		case MidiTriggerMap::TargetKind::PatternTrackMute: return "patterntrackmute";
		case MidiTriggerMap::TargetKind::MixerChannelMute: return "mixermute";
	}
	return "";
}

BoolModel* resolve(const QString& kind, int index)
{
	if (index < 0) { return nullptr; }
	if (kind == "songtrackmute" || kind == "patterntrackmute")
	{
		const auto& tracks = kind == "songtrackmute" ? Engine::getSong()->tracks() : Engine::patternStore()->tracks();
		return static_cast<std::size_t>(index) < tracks.size() ? tracks[index]->getMutedModel() : nullptr;
	}
	if (kind == "mixermute")
	{
		Mixer* mixer = Engine::mixer();
		return index < static_cast<int>(mixer->numChannels()) ? &mixer->mixerChannel(index)->m_muteModel : nullptr;
	}
	return nullptr;
}

} // namespace




MidiTriggerMap* MidiTriggerMap::instance()
{
	// never deleted: the MIDI client may still hold the port while shutting down
	static auto* s_instance = new MidiTriggerMap;
	return s_instance;
}




MidiTriggerMap::MidiTriggerMap() :
	Model(nullptr, tr("MIDI-Trigger"))
{
	m_lastValues.fill(UnknownValue); // Custom: the first value of a CC always sets the state
	MidiClient* client = Engine::audioEngine()->midiClient();
	if (client == nullptr) { return; }

	m_port = std::make_unique<MidiPort>(tr("MIDI-Trigger"), client, this, this, MidiPort::Mode::Input);
	// listen to all MIDI inputs, also to devices that show up later (hot plug, rescan)
	connect(m_port.get(), &MidiPort::readablePortsChanged, this, &MidiTriggerMap::subscribeAllPorts,
		Qt::QueuedConnection);
	subscribeAllPorts();
	qInfo("MIDI-Trigger: Eingaenge: %s", qPrintable(QStringList(m_port->readablePorts().keys()).join(", ")));
	{
		QStringList ports;
		const auto map = m_port->readablePorts();
		for (auto it = map.constBegin(); it != map.constEnd(); ++it) { ports << it.key() + (it.value() ? " [abonniert]" : " [NICHT abonniert]"); }
		trigLog("Eingaenge: " + ports.join(", "));
	}
}




MidiTriggerMap::~MidiTriggerMap() = default;




void MidiTriggerMap::subscribeAllPorts()
{
	if (!m_port) { return; }
	const MidiPort::Map ports = m_port->readablePorts();
	for (auto it = ports.constBegin(); it != ports.constEnd(); ++it)
	{
		if (!it.value())
		{
			m_port->subscribeReadablePort(it.key(), true);
			trigLog("Eingang abonniert: '" + it.key() + "'");
		}
	}
}




std::optional<std::pair<MidiTriggerMap::TargetKind, int>> MidiTriggerMap::locate(const BoolModel* model)
{
	if (model == nullptr) { return std::nullopt; }

	const auto findIn = [model](const TrackContainer::TrackList& tracks) -> int {
		for (std::size_t i = 0; i < tracks.size(); ++i)
		{
			if (tracks[i]->getMutedModel() == model) { return static_cast<int>(i); }
		}
		return -1;
	};
	if (const int i = findIn(Engine::getSong()->tracks()); i >= 0) { return std::pair{TargetKind::SongTrackMute, i}; }
	if (const int i = findIn(Engine::patternStore()->tracks()); i >= 0)
	{
		return std::pair{TargetKind::PatternTrackMute, i};
	}

	Mixer* mixer = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		if (&mixer->mixerChannel(i)->m_muteModel == model) { return std::pair{TargetKind::MixerChannelMute, i}; }
	}
	return std::nullopt;
}




QString MidiTriggerMap::targetName(const BoolModel* model)
{
	const auto where = locate(model);
	if (!where) { return tr("(gel\xc3\xb6scht)"); }

	const auto [kind, index] = *where;
	switch (kind)
	{
		case TargetKind::SongTrackMute:
			return tr("Spur \"%1\" stumm").arg(Engine::getSong()->tracks()[index]->name());
		case TargetKind::PatternTrackMute:
			return tr("Pattern-Spur \"%1\" stumm").arg(Engine::patternStore()->tracks()[index]->name());
		case TargetKind::MixerChannelMute:
		{
			if (index == 0) { return tr("Mixer Master stumm"); }
			const QString name = Engine::mixer()->mixerChannel(index)->m_name;
			return name.isEmpty() ? tr("Mixer-Kanal %1 stumm").arg(index)
				: tr("Mixer-Kanal %1 (%2) stumm").arg(index).arg(name);
		}
	}
	return QString();
}




QString MidiTriggerMap::describe(const Entry& entry)
{
	QStringList parts;
	if (entry.controller >= 0)
	{
		const QString channel = entry.channel == 0 ? tr("alle Kan\xc3\xa4le") : tr("Kanal %1").arg(entry.channel);
		QString text = tr("MIDI-Trigger: %1, CC %2").arg(channel).arg(entry.controller);
		if (!entry.device.isEmpty()) { text += " (" + entry.device + ")"; }
		parts << text;
	}
	if (entry.key != 0) { parts << tr("Taste: %1").arg(keyName(entry.key)); }
	return parts.join(", ");
}




bool MidiTriggerMap::isSupportedKey(int key)
{
	return (key >= Qt::Key_0 && key <= Qt::Key_9) || (key >= Qt::Key_A && key <= Qt::Key_Z);
}




QString MidiTriggerMap::keyName(int key)
{
	return isSupportedKey(key) ? QString(QChar(key)) : QString();
}




void MidiTriggerMap::setKey(BoolModel* target, int key)
{
	if (target == nullptr) { return; }
	if (!isSupportedKey(key)) { key = 0; }
	bool removeIt = false;
	int removeId = 0;
	{
		const auto lock = std::lock_guard{m_mutex};
		auto it = std::ranges::find_if(m_entries, [target](const Entry& e) { return e.target == target; });
		if (it == m_entries.end())
		{
			if (key == 0) { return; }
			m_entries.push_back(Entry{});
			it = m_entries.end() - 1;
			it->id = m_nextId++;
			it->target = target;
			it->controller = -1;
		}
		it->key = key;
		removeIt = it->key == 0 && it->controller < 0;
		removeId = it->id;
	}
	if (removeIt) { removeEntry(removeId); return; }
	watch(target);
	emit entriesChanged();
	if (!m_restoring && Engine::getSong()) { Engine::getSong()->setModified(); }
}




void MidiTriggerMap::clearController(BoolModel* target)
{
	const auto e = entryFor(target);
	if (!e) { return; }
	if (e->key == 0) { removeEntry(e->id); return; }
	setTrigger(target, e->channel, -1, e->device);
}




bool MidiTriggerMap::triggerKey(int key)
{
	if (!isSupportedKey(key)) { return false; }
	std::vector<int> ids;
	{
		const auto lock = std::lock_guard{m_mutex};
		for (const auto& e : m_entries)
		{
			if (e.key == key) { ids.push_back(e.id); }
		}
	}
	trigLog(QString("TASTE %1 -> %2 Treffer").arg(keyName(key)).arg(ids.size()));
	for (const int id : ids) { toggle(id); }
	return !ids.empty();
}




std::vector<MidiTriggerMap::Entry> MidiTriggerMap::entries() const
{
	const auto lock = std::lock_guard{m_mutex};
	return m_entries;
}




std::optional<MidiTriggerMap::Entry> MidiTriggerMap::entryFor(const BoolModel* model) const
{
	if (model == nullptr) { return std::nullopt; }
	const auto lock = std::lock_guard{m_mutex};
	const auto it = std::ranges::find_if(m_entries, [model](const Entry& e) { return e.target == model; });
	if (it == m_entries.end()) { return std::nullopt; }
	return *it;
}




void MidiTriggerMap::watch(BoolModel* target)
{
	// a deleted track / mixer channel removes its trigger (no dangling entries)
	connect(target, &QObject::destroyed, this, &MidiTriggerMap::removeTarget, Qt::UniqueConnection);

	// Custom: log every change of this mute button, whoever made it
	if (m_logWatched.contains(target)) { return; }
	m_logWatched.insert(target);
	connect(target, &QObject::destroyed, this, [this, target] { m_logWatched.remove(target); });
	const auto last = std::make_shared<int>(target->value() ? 1 : 0);
	connect(target, &Model::dataChanged, this, [this, target, last] {
		const int v = target->value() ? 1 : 0;
		if (v == *last) { return; }
		*last = v;
		const bool gui = QThread::currentThread() == QCoreApplication::instance()->thread();
		trigLog(QString("MUTE  '%1' -> %2  (%3)").arg(gui ? targetName(target) : QString("?"))
			.arg(v ? "stumm" : "an")
			.arg(m_inToggle ? "durch Trigger" : gui ? "andere Quelle: Maus/Solo/Gruppe/Sync" : "Audio-Thread: Automation"));
	}, Qt::DirectConnection);
}




void MidiTriggerMap::setTrigger(BoolModel* target, int channel, int controller, const QString& device)
{
	if (target == nullptr) { return; }
	{
		const auto lock = std::lock_guard{m_mutex};
		auto it = std::ranges::find_if(m_entries, [target](const Entry& e) { return e.target == target; });
		if (it == m_entries.end())
		{
			m_entries.push_back(Entry{});
			it = m_entries.end() - 1;
			it->id = m_nextId++;
			it->target = target;
		}
		it->channel = std::clamp(channel, 0, MidiChannelCount);
		it->controller = std::clamp(controller, -1, MidiControllerCount - 1);
		it->device = device;
	}
	watch(target);
	emit entriesChanged();
	if (!m_restoring && Engine::getSong()) { Engine::getSong()->setModified(); }
}




void MidiTriggerMap::removeTrigger(const BoolModel* target)
{
	if (const auto e = entryFor(target)) { removeEntry(e->id); }
}




void MidiTriggerMap::removeEntry(int id)
{
	BoolModel* target = nullptr;
	{
		const auto lock = std::lock_guard{m_mutex};
		const auto it = std::ranges::find_if(m_entries, [id](const Entry& e) { return e.id == id; });
		if (it == m_entries.end()) { return; }
		target = it->target;
		m_entries.erase(it);
	}
	if (target) { disconnect(target, &QObject::destroyed, this, &MidiTriggerMap::removeTarget); }
	emit entriesChanged();
	if (Engine::getSong()) { Engine::getSong()->setModified(); }
}




void MidiTriggerMap::removeTarget(QObject* target)
{
	bool removed = false;
	{
		const auto lock = std::lock_guard{m_mutex};
		// QPointer is already null here (or about to be): drop those and the one being destroyed
		removed = std::erase_if(m_entries, [target](const Entry& e) {
			return e.target.isNull() || static_cast<QObject*>(e.target.data()) == target;
		}) > 0;
	}
	if (removed) { emit entriesChanged(); }
}




void MidiTriggerMap::clear()
{
	std::vector<Entry> old;
	{
		const auto lock = std::lock_guard{m_mutex};
		old.swap(m_entries);
	}
	for (const auto& e : old)
	{
		if (e.target) { disconnect(e.target, &QObject::destroyed, this, &MidiTriggerMap::removeTarget); }
	}
	if (!old.empty()) { emit entriesChanged(); }
}




void MidiTriggerMap::processInEvent(const MidiEvent& event, const TimePos&, f_cnt_t)
{
	// MIDI thread
	const auto type = event.type();
	if (type == MidiSync || type == MidiActiveSensing || type == MidiTick) { return; } // clock spam
	{
		MidiClient* client = Engine::audioEngine()->midiClient();
		trigLog("EIN   " + eventText(event) + "  von '" + (client ? client->sourcePortName(event) : QString()) + "'");
	}
	if (type != MidiControlChange) { return; }

	const int channel = event.channel();
	const int controller = event.controllerNumber();
	if (channel < 0 || channel >= MidiChannelCount || controller < 0 || controller >= MidiControllerCount) { return; }
	const auto value = static_cast<unsigned char>(std::min<int>(event.controllerValue(), 127));

	std::vector<int> fire;
	bool pressed = false; // state change to > 0 (unmute) ...
	bool released = false; // ... or to 0 (mute)
	bool needDevice = false;
	{
		const auto lock = std::lock_guard{m_mutex};
		auto& last = m_lastValues[channel * MidiControllerCount + controller];
		// Custom: every change of the pad state (0 <-> > 0) is one press and toggles the target. A toggle
		// pad sends 127 / 0 on alternate presses, so each press switches - also when the track was
		// changed meanwhile (mouse, solo). A momentary pad sends > 0 on press and 0 on release: the
		// release is ignored (released quickly, or the CC was already seen as momentary).
		// Repeated equal states (same CC from two ports, knob moving within 1..127) do nothing.
		const std::size_t slot = channel * MidiControllerCount + controller;
		const int previous = last == UnknownValue ? -1 : last;
		pressed = value >= PressThreshold && (last == UnknownValue || last < PressThreshold);
		released = value < PressThreshold && (last == UnknownValue || last >= PressThreshold);
		last = value;

		if (pressed) { m_pressTimes[slot] = nowMs(); }
		if (released)
		{
			const auto held = nowMs() - m_pressTimes[slot];
			if (held < MomentaryReleaseMs && !m_momentary[slot])
			{
				m_momentary[slot] = true;
				trigLog(QString("      -> Pad gilt ab jetzt als Momentary (0 nach %1 ms)").arg(held));
			}
			if (m_momentary[slot])
			{
				trigLog(QString("      -> ignoriert: Loslassen eines Momentary-Pads (%1 ms gehalten)").arg(held));
				return;
			}
		}

		if (!pressed && !released)
		{
			trigLog(QString("      -> ignoriert: Zustand unveraendert (vorher %1)").arg(previous));
			return;
		}
		// learning: only a press counts
		if (m_learning && !pressed) { trigLog("      -> ignoriert: Lernmodus, nur Werte > 0"); return; }

		if (!m_learning)
		{
			for (const auto& e : m_entries)
			{
				if (e.controller == controller && (e.channel == 0 || e.channel == channel + 1))
				{
					fire.push_back(e.id);
					needDevice = needDevice || !e.device.isEmpty();
				}
			}
		}
		{
			QStringList names;
			for (const auto& e : m_entries)
			{
				if (std::ranges::find(fire, e.id) != fire.end()) { names << QString("id=%1").arg(e.id); }
			}
			trigLog(QString("      -> Druck (%1): %2 Treffer %3%4").arg(pressed ? "an" : "aus").arg(fire.size())
				.arg(names.join(" ")).arg(m_learning ? " [Lernmodus]" : ""));
		}
		// Custom: diagnosis in logs/lmms-session.log (one line per state change, not per knob movement)
		qInfo("MIDI-Trigger: CC ch=%d cc=%d wert=%d (%s) -> %d Treffer (learning=%d, eintraege=%d)",
			channel + 1, controller, value, pressed ? "an" : "aus", static_cast<int>(fire.size()),
			m_learning ? 1 : 0, static_cast<int>(m_entries.size()));
	}

	MidiClient* client = Engine::audioEngine()->midiClient();
	const QString device = (m_learning || needDevice) && client ? client->sourcePortName(event) : QString();

	if (m_learning)
	{
		// queued into the GUI thread (receivers live there)
		emit ccReceived(channel + 1, controller, device);
		return;
	}

	for (const int id : fire)
	{
		QMetaObject::invokeMethod(this, [this, id, device] {
			// GUI thread: check the device filter here, the entry may have changed meanwhile
			if (const auto e = [&]() -> std::optional<Entry> {
					const auto lock = std::lock_guard{m_mutex};
					const auto it = std::ranges::find_if(m_entries, [id](const Entry& x) { return x.id == id; });
					return it == m_entries.end() ? std::nullopt : std::optional<Entry>{*it};
				}(); e && (e->device.isEmpty() || e->device == device))
			{
				// Alt held: the GUI selects the target (focus in the mixer, clip variants) instead
				if (m_selectHandler && e->target && m_selectHandler(e->target))
				{
					trigLog(QString("      id=%1: Strg/Alt gehalten -> nur ausgewaehlt, kein Mute").arg(id));
					qInfo("MIDI-Trigger: id=%d von Strg/Alt-Auswahl uebernommen (kein Mute)", id);
					return;
				}
				qInfo("MIDI-Trigger: id=%d umschalten (ziel=%s)", id, e->target ? "ok" : "geloescht");
				trigLog(QString("      id=%1: schalte '%2' um (war %3)").arg(id).arg(targetName(e->target))
					.arg(e->target ? (e->target->value() ? "stumm" : "an") : "geloescht"));
				toggle(id);
			}
			else
			{
				trigLog(QString("      id=%1: nicht ausgeloest (Eintrag weg oder Geraet '%2' passt nicht)").arg(id).arg(device));
				qInfo("MIDI-Trigger: id=%d nicht ausgeloest (eintrag weg oder geraet '%s' passt nicht)", id,
					qPrintable(device));
			}
		}, Qt::QueuedConnection);
	}
}




void MidiTriggerMap::toggle(int id)
{
	QPointer<BoolModel> target;
	{
		const auto lock = std::lock_guard{m_mutex};
		const auto it = std::ranges::find_if(m_entries, [id](const Entry& e) { return e.id == id; });
		if (it == m_entries.end()) { return; }
		target = it->target;
	}
	// exactly what a click on the button does (journalled, solo/group logic via dataChanged)
	if (!target) { return; }
	const bool before = target->value();
	m_inToggle = true;
	target->setValue(!before);
	m_inToggle = false;
	const bool after = target->value();
	trigLog(QString("      id=%1: Ergebnis %2 -> %3%4").arg(id).arg(before ? "stumm" : "an").arg(after ? "stumm" : "an")
		.arg(after == before ? "  !! KEINE AENDERUNG" : ""));
	// a moment later: did something else (solo, sync, automation) change it back?
	QTimer::singleShot(300, this, [id, target, after] {
		if (!target) { return; }
		const bool now = target->value();
		trigLog(QString("      id=%1: nach 300 ms %2%3").arg(id).arg(now ? "stumm" : "an")
			.arg(now != after ? "  !! WIEDER ZURUECKGESETZT" : " (ok)"));
	});
}




void MidiTriggerMap::saveState(QDomDocument& doc, QDomElement& parent)
{
	const auto list = entries();
	QDomElement node = doc.createElement(nodeName());
	for (const auto& e : list)
	{
		const auto where = locate(e.target);
		if (!where) { continue; }
		QDomElement t = doc.createElement("trigger");
		t.setAttribute("target", kindName(where->first));
		t.setAttribute("index", where->second);
		t.setAttribute("channel", e.channel);
		t.setAttribute("cc", e.controller);
		if (e.key != 0) { t.setAttribute("key", keyName(e.key)); }
		if (!e.device.isEmpty()) { t.setAttribute("device", e.device); }
		node.appendChild(t);
	}
	if (node.hasChildNodes()) { parent.appendChild(node); }
}




void MidiTriggerMap::restoreState(const QDomElement& element)
{
	clear();
	m_restoring = true;
	for (auto t = element.firstChildElement("trigger"); !t.isNull(); t = t.nextSiblingElement("trigger"))
	{
		BoolModel* target = resolve(t.attribute("target"), t.attribute("index", "-1").toInt());
		if (target == nullptr) { continue; }
		const int cc = t.attribute("cc", "-1").toInt();
		if (cc >= 0) { setTrigger(target, t.attribute("channel").toInt(), cc, t.attribute("device")); }
		const QString key = t.attribute("key").toUpper();
		if (key.size() == 1) { setKey(target, key[0].unicode()); }
	}
	m_restoring = false;
	for (const auto& e : entries())
	{
		trigLog(QString("TRIGGER id=%1 '%2': %3%4 (jetzt %5)").arg(e.id).arg(targetName(e.target)).arg(describe(e))
			.arg(e.device.isEmpty() ? QString() : " Geraet '" + e.device + "'")
			.arg(e.target ? (e.target->value() ? "stumm" : "an") : "-"));
	}
}


} // namespace lmms
