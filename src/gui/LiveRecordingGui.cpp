/*
 * LiveRecordingGui.cpp - Custom (PtH-LMMS), EXPERIMENTAL: arm button for sample tracks, start/stop of the
 *                        live recording and the clips created from it (see LiveRecorder.h)
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "LiveRecordingGui.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QTimer>
#include <QToolButton>

#include <sndfile.h>

#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "LiveRecorder.h"
#include "MainWindow.h"
#include "SampleClip.h"
#include "SampleTrack.h"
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

const char* const ConfigSection = "liverecording";

QString recordingsDir()
{
	const QString project = Engine::getSong()->projectFileName();
	return project.isEmpty()
		? ConfigManager::inst()->userSamplesDir() + "Recordings"
		: QFileInfo(project).absolutePath() + "/Recordings";
}

QString safeName(QString name)
{
	static const QString forbidden = "\\/:*?\"<>|";
	for (auto& c : name)
	{
		if (forbidden.contains(c) || c.unicode() < 32) { c = '_'; }
	}
	return name.trimmed().isEmpty() ? QString("Spur") : name.trimmed();
}

bool writeWav(const QString& path, const std::vector<SampleFrame>& frames, sample_rate_t sampleRate)
{
	SF_INFO info{};
	info.samplerate = static_cast<int>(sampleRate);
	info.channels = 2;
	info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
#ifdef LMMS_BUILD_WIN32
	SNDFILE* file = sf_wchar_open(reinterpret_cast<const wchar_t*>(path.utf16()), SFM_WRITE, &info);
#else
	SNDFILE* file = sf_open(path.toUtf8().constData(), SFM_WRITE, &info);
#endif
	if (file == nullptr) { return false; }
	const auto written = sf_writef_float(file, reinterpret_cast<const float*>(frames.data()),
		static_cast<sf_count_t>(frames.size()));
	sf_close(file);
	return written == static_cast<sf_count_t>(frames.size());
}

QString synthTapName(LiveRecorder::SynthTap tap)
{
	switch (tap)
	{
	case LiveRecorder::SynthTap::Raw: return LiveRecordingGui::tr("roh, ohne Effekte");
	case LiveRecorder::SynthTap::TrackFx: return LiveRecordingGui::tr("mit Spur-Effekten");
	case LiveRecorder::SynthTap::Mixer: return LiveRecordingGui::tr("mit Mixer-Kanal");
	}
	return {};
}

QString tooltipFor(bool armed, bool instrument)
{
	if (instrument)
	{
		return (armed
			? LiveRecordingGui::tr("Synth-Aufnahme scharf (%1): Mit dem roten Aufnahmeknopf im Song-Editor "
				"l\xc3\xa4uft der Song, du spielst live und h\xc3\xb6rst alles wie immer. Der Synth wird als Sample "
				"auf eine Sample-Spur unter dieser Spur aufgenommen.")
			: LiveRecordingGui::tr("Synth dieser Spur als Sample aufnehmen (%1). Rechtsklick: mit oder ohne Effekte"))
			.arg(synthTapName(LiveRecorder::synthTap()));
	}
	QString tip = armed
		? LiveRecordingGui::tr("Aufnahme scharf (experimentell): Der Eingang ist auf dieser Spur zu h\xc3\xb6ren. "
			"Mit dem roten Aufnahmeknopf im Song-Editor l\xc3\xa4uft der Song und der Eingang wird hier aufgenommen.")
		: LiveRecordingGui::tr("F\xc3\xbcr Aufnahme scharf schalten (experimentell). Rechtsklick: Optionen");
	if (!LiveRecorder::captureAvailable())
	{
		tip += LiveRecordingGui::tr("\n\nKein Eingang aktiv: In den Einstellungen \xe2\x86\x92 Audio ein Eingabeger\xc3\xa4t "
			"w\xc3\xa4hlen (PortAudio oder SDL) und LMMS neu starten.");
	}
	return tip;
}

} // namespace


LiveRecordingGui* LiveRecordingGui::instance()
{
	static LiveRecordingGui* s_instance = new LiveRecordingGui;
	return s_instance;
}


LiveRecordingGui::LiveRecordingGui()
{
	LiveRecorder::setMonitoring(ConfigManager::inst()->value(ConfigSection, "monitor", "1").toInt() != 0);
	LiveRecorder::setManualOffsetMs(ConfigManager::inst()->value(ConfigSection, "offsetms", "0").toInt());
	LiveRecorder::setMonitorSync(ConfigManager::inst()->value(ConfigSection, "monitorsync", "1").toInt() != 0);
	LiveRecorder::setMonitorSyncOffsetMs(ConfigManager::inst()->value(ConfigSection, "syncoffsetms", "0").toInt());
	LiveRecorder::setSynthTap(static_cast<LiveRecorder::SynthTap>(
		std::clamp(ConfigManager::inst()->value(ConfigSection, "synthtap", "0").toInt(), 0, 2)));
	connect(Engine::getSong(), &Song::playbackStateChanged, this, &LiveRecordingGui::playbackStateChanged);
}


void LiveRecordingGui::setArmed(Track* track)
{
	if (m_armed == track) { return; }
	if (m_armed) { disconnect(m_armed, nullptr, this, nullptr); }
	m_armed = track;
	if (track != nullptr)
	{
		// (destroyed: the engine only compares the pointer, but it must not be armed any longer)
		connect(track, &QObject::destroyed, this, [this] {
			LiveRecorder::setArmedTrack(nullptr);
			emit armedChanged();
		});
	}
	LiveRecorder::setArmedTrack(track, dynamic_cast<InstrumentTrack*>(track));
	emit armedChanged();
}


QToolButton* LiveRecordingGui::createArmButton(Track* track, QWidget* parent)
{
	auto button = new QToolButton(parent);
	button->setObjectName("recordArmButton");
	button->setCheckable(true);
	button->setText(QString::fromUtf8("\xe2\x97\x8f"));
	button->setFixedSize(16, 26);
	button->setFocusPolicy(Qt::NoFocus);
	button->setContextMenuPolicy(Qt::CustomContextMenu);
	button->setStyleSheet("QToolButton { color: #6b7078; background: transparent; border: none; font-size: 11px; }"
		"QToolButton:hover { color: #c06060; }"
		"QToolButton:checked { color: #ff4040; }");

	const QPointer<Track> guard(track);
	const bool instrument = dynamic_cast<InstrumentTrack*>(track) != nullptr;
	const auto update = [button, guard, instrument] {
		const bool armed = guard && instance()->armedTrack() == guard;
		button->setChecked(armed);
		button->setToolTip(tooltipFor(armed, instrument));
	};
	update();
	connect(instance(), &LiveRecordingGui::armedChanged, button, update);
	connect(button, &QToolButton::clicked, button, [guard, update] {
		if (!guard) { return; }
		if (LiveRecorder::isRecording())
		{
			// the armed track cannot change during a recording
			update();
			return;
		}
		instance()->setArmed(instance()->armedTrack() == guard ? nullptr : guard.data());
		update();
	});
	connect(button, &QToolButton::customContextMenuRequested, button, [button, instrument, update] {
		instance()->showOptionsMenu(button, instrument);
		update();
	});
	return button;
}


void LiveRecordingGui::showOptionsMenu(QWidget* button, bool instrument)
{
	QMenu menu(button);
	if (instrument)
	{
		// Custom (synth recording): which signal of the synth is recorded (heard is always everything)
		menu.addSection(tr("Aufnehmen (h\xc3\xb6ren tust du immer alles)"));
		const std::pair<LiveRecorder::SynthTap, QString> taps[] = {
			{LiveRecorder::SynthTap::Raw, tr("Roh: nur der Synth, ohne Effekte (vor VOL/PAN)")},
			{LiveRecorder::SynthTap::TrackFx, tr("Mit Spur-Effekten (FX-Kette der Spur, VOL/PAN)")},
			{LiveRecorder::SynthTap::Mixer, tr("Mit Mixer-Kanal (inkl. Mixer-Effekte und Fader; "
				"alles, was auf dem Kanal liegt)")},
		};
		for (const auto& [tap, label] : taps)
		{
			auto action = menu.addAction(label);
			action->setCheckable(true);
			action->setChecked(LiveRecorder::synthTap() == tap);
			action->setEnabled(!LiveRecorder::isRecording());
			const auto value = tap;
			connect(action, &QAction::triggered, this, [value] {
				LiveRecorder::setSynthTap(value);
				ConfigManager::inst()->setValue(ConfigSection, "synthtap", QString::number(static_cast<int>(value)));
			});
		}
		menu.addSeparator();
		menu.addAction(tr("Aufnahmeordner: %1").arg(QDir::toNativeSeparators(recordingsDir())))->setEnabled(false);
		menu.exec(QCursor::pos());
		return;
	}
	auto monitor = menu.addAction(tr("Eingang mith\xc3\xb6ren (\xc3\xbc" "ber die scharfe Spur)"));
	monitor->setCheckable(true);
	monitor->setChecked(LiveRecorder::monitoring());
	connect(monitor, &QAction::toggled, this, [](bool on) {
		LiveRecorder::setMonitoring(on);
		ConfigManager::inst()->setValue(ConfigSection, "monitor", on ? "1" : "0");
	});
	// Custom (monitor sync): the beat waits for the monitored input
	const double sampleRate = Engine::audioEngine()->outputSampleRate();
	const auto syncMs = std::lround(LiveRecorder::syncDelayFrames() * 1000.0 / sampleRate);
	auto sync = menu.addAction(LiveRecorder::syncDelayFrames() > 0
		? tr("Song beim Mith\xc3\xb6ren verz\xc3\xb6gern, damit der Eingang im Takt klingt (jetzt %1 ms)").arg(syncMs)
		: tr("Song beim Mith\xc3\xb6ren verz\xc3\xb6gern, damit der Eingang im Takt klingt"));
	sync->setCheckable(true);
	sync->setChecked(LiveRecorder::monitorSync());
	connect(sync, &QAction::toggled, this, [](bool on) {
		LiveRecorder::setMonitorSync(on);
		ConfigManager::inst()->setValue(ConfigSection, "monitorsync", on ? "1" : "0");
	});
	menu.addAction(tr("Mith\xc3\xb6r-Verz\xc3\xb6gerung korrigieren... (%1 ms)")
		.arg(LiveRecorder::monitorSyncOffsetMs()), this, [button] {
		bool ok = false;
		const int ms = QInputDialog::getInt(button, tr("Mith\xc3\xb6r-Verz\xc3\xb6gerung"),
			tr("Der Song wird automatisch um die Eingangs-Verz\xc3\xb6gerung nach hinten geschoben.\n"
				"Klingt der Eingang (z.B. TB-03) immer noch zu sp\xc3\xa4t: Wert erh\xc3\xb6hen.\n"
				"Klingt er zu fr\xc3\xbch: Wert verringern (negativ).\n\nKorrektur in ms:"),
			LiveRecorder::monitorSyncOffsetMs(), -500, 500, 1, &ok);
		if (!ok) { return; }
		LiveRecorder::setMonitorSyncOffsetMs(ms);
		ConfigManager::inst()->setValue(ConfigSection, "syncoffsetms", QString::number(ms));
	});
	menu.addSeparator();
	const double sr = sampleRate;
	menu.addAction(tr("Latenzausgleich... (jetzt %1 ms)")
		.arg(std::lround(LiveRecorder::latencyFrames() * 1000.0 / sr)), this, [this, button] {
		bool ok = false;
		const int ms = QInputDialog::getInt(button, tr("Latenzausgleich"),
			tr("Automatisch gesch\xc3\xa4tzt: %1 ms. Zus\xc3\xa4tzlicher Ausgleich in ms\n"
				"(gr\xc3\xb6\xc3\x9f" "er = Aufnahme wird weiter nach vorne geschoben, negativ = nach hinten):")
				.arg(std::lround((LiveRecorder::latencyFrames()
					- LiveRecorder::manualOffsetMs() * Engine::audioEngine()->outputSampleRate() / 1000.0)
					* 1000.0 / Engine::audioEngine()->outputSampleRate())),
			LiveRecorder::manualOffsetMs(), -2000, 2000, 1, &ok);
		if (!ok) { return; }
		LiveRecorder::setManualOffsetMs(ms);
		ConfigManager::inst()->setValue(ConfigSection, "offsetms", QString::number(ms));
	});
	menu.addSeparator();
	menu.addAction(tr("Aufnahmeordner: %1").arg(QDir::toNativeSeparators(recordingsDir())))->setEnabled(false);
	if (!LiveRecorder::captureAvailable())
	{
		menu.addAction(tr("Kein Eingang aktiv (Einstellungen \xe2\x86\x92 Audio)"))->setEnabled(false);
	}
	menu.exec(QCursor::pos());
}


bool LiveRecordingGui::startRecording()
{
	auto parent = getGUI()->mainWindow();
	if (!m_armed)
	{
		QMessageBox::information(parent, tr("Aufnahme"),
			tr("Keine Spur ist f\xc3\xbcr die Aufnahme scharf geschaltet.\n\n"
				"Klicke im Kopf einer Sample-Spur (Audio-Eingang) oder einer Instrumentspur (Synth) auf den "
				"kleinen Punkt \xe2\x97\x8f (wird rot), dann auf den Aufnahmeknopf."));
		return false;
	}
	if (!LiveRecorder::armedIsInstrument() && !LiveRecorder::captureAvailable())
	{
		QMessageBox::warning(parent, tr("Aufnahme"),
			tr("Der Audio-Treiber liefert keinen Eingang.\n\n"
				"Einstellungen \xe2\x86\x92 Audio: PortAudio (oder SDL) w\xc3\xa4hlen, dort ein Eingabeger\xc3\xa4t "
				"einstellen (z.B. den TB-03 oder das Audio-Interface) und LMMS neu starten."));
		return false;
	}
	if (LiveRecorder::isRecording()) { return false; }
	LiveRecorder::start();
	return true;
}


void LiveRecordingGui::playbackStateChanged()
{
	if (LiveRecorder::isRecording() && !Engine::getSong()->isPlaying())
	{
		// (after the stop, so that the clips are not created inside the signal of the song)
		QTimer::singleShot(0, this, &LiveRecordingGui::finishRecording);
	}
}


void LiveRecordingGui::finishRecording()
{
	if (!LiveRecorder::isRecording()) { return; }
	const auto take = LiveRecorder::stop();
	if (m_armed == nullptr || take.stream.empty() || take.segments.empty()) { return; }
	// Custom (synth recording): an armed instrument records onto a sample track below it
	const auto instrument = dynamic_cast<InstrumentTrack*>(m_armed.data());
	const auto sourceName = m_armed->name();
	bool peakChecked = false;
	SampleTrack* track = nullptr;
	if (instrument == nullptr) { track = dynamic_cast<SampleTrack*>(m_armed.data()); }
	else
	{
		// only create the track if something was played
		float peak = 0;
		for (const auto& frame : take.stream) { peak = std::max({peak, std::abs(frame[0]), std::abs(frame[1])}); }
		if (peak < 1e-4f)
		{
			QMessageBox::information(getGUI()->mainWindow(), tr("Aufnahme"),
				tr("Der Synth von \"%1\" war w\xc3\xa4hrend der Aufnahme still, es wurde nichts angelegt.").arg(sourceName));
			return;
		}
		peakChecked = true;
		track = targetTrackFor(instrument);
	}
	if (track == nullptr) { return; }

	const float framesPerTick = Engine::framesPerTick(take.sampleRate);
	const auto stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss");
	const QString dir = recordingsDir();
	QDir().mkpath(dir);

	std::vector<SampleClip*> created;
	bool anySignal = false;
	int takeNumber = 0;
	track->addJournalCheckPoint();
	for (std::size_t s = 0; s < take.segments.size(); ++s)
	{
		const auto& segment = take.segments[s];
		const f_cnt_t begin = segment.streamStart + take.latencyFrames;
		const f_cnt_t end = s + 1 < take.segments.size()
			? take.segments[s + 1].streamStart + take.latencyFrames
			: static_cast<f_cnt_t>(take.stream.size());
		const f_cnt_t streamEnd = std::min<f_cnt_t>(end, static_cast<f_cnt_t>(take.stream.size()));
		if (streamEnd <= begin || streamEnd - begin < take.sampleRate / 5) { continue; } // shorter than 0.2 s
		const f_cnt_t available = streamEnd - begin;

		// the clip starts on a whole tick: the part of the tick before the first frame becomes silence
		const auto startTick = static_cast<tick_t>(std::floor(segment.songStartTick));
		const auto pad = static_cast<f_cnt_t>(std::lround((segment.songStartTick - startTick) * framesPerTick));
		std::vector<SampleFrame> audio(pad + available);
		std::copy_n(take.stream.begin() + begin, available, audio.begin() + pad);

		float peak = 0;
		for (const auto& frame : audio) { peak = std::max({peak, std::abs(frame[0]), std::abs(frame[1])}); }
		if (peak < 1e-4f) { continue; }
		anySignal = true;

		++takeNumber;
		QString file = QString("%1 %2").arg(safeName(instrument ? sourceName + " Rec" : track->name()), stamp);
		if (take.segments.size() > 1) { file += QString(" Take %1").arg(takeNumber); }
		const QString path = dir + "/" + file + ".wav";
		if (!writeWav(path, audio, take.sampleRate))
		{
			QMessageBox::warning(getGUI()->mainWindow(), tr("Aufnahme"),
				tr("Die Aufnahme konnte nicht gespeichert werden:\n%1").arg(QDir::toNativeSeparators(path)));
			continue;
		}

		const TimePos pos(startTick);
		const TimePos clipEnd = pos + TimePos::fromFrames(static_cast<f_cnt_t>(audio.size()), framesPerTick);
		// a new take covers what was there: the older clips in that range are muted (undo brings them back)
		for (auto clip : track->getClips())
		{
			if (clip->startPosition() < clipEnd && clip->endPosition() > pos && !clip->isMuted()) { clip->setMuted(true); }
		}
		if (auto clip = dynamic_cast<SampleClip*>(track->createClip(pos)))
		{
			clip->setSampleFile(path);
			created.push_back(clip);
		}
	}

	if (!anySignal && !peakChecked)
	{
		QMessageBox::information(getGUI()->mainWindow(), tr("Aufnahme"),
			tr("Am Eingang kam nur Stille an, es wurde nichts angelegt.\n\n"
				"Pr\xc3\xbc" "fe in den Einstellungen \xe2\x86\x92 Audio das Eingabeger\xc3\xa4t."));
		return;
	}
	Engine::getSong()->setModified();
	TextFloat::displayMessage(tr("Aufnahme"),
		tr("%n Aufnahme(n) auf \"%1\" gespeichert (Ordner Recordings).", "", static_cast<int>(created.size()))
			.arg(track->name()), embed::getIconPixmap("record"), 4000);
}

SampleTrack* LiveRecordingGui::targetTrackFor(InstrumentTrack* instrument)
{
	// every recording gets a new track (never reused, user's wish): "<synth> Rec", "<synth> Rec 2", ...
	const QString baseName = instrument->name() + " Rec";
	const auto isRecTrack = [&baseName](const Track* track) {
		return dynamic_cast<const SampleTrack*>(track) != nullptr
			&& (track->name() == baseName || track->name().startsWith(baseName + " "));
	};
	QString name = baseName;
	for (int n = 2;; ++n)
	{
		const auto& tracks = Engine::getSong()->tracks();
		if (std::none_of(tracks.begin(), tracks.end(), [&name](const Track* t) { return t->name() == name; })) { break; }
		name = QString("%1 %2").arg(baseName).arg(n);
	}
	auto songEditor = getGUI()->songEditor();
	if (songEditor == nullptr || songEditor->m_editor == nullptr) { return nullptr; }
	auto tcv = songEditor->m_editor;
	auto sampleTrack = static_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	auto view = tcv->createTrackView(sampleTrack);
	sampleTrack->setName(name);

	// a track of its own (not a child of the synth), right below the synth, its child tracks and the earlier
	// recordings of it; it is a sibling of the synth, so it stays inside the group the synth may be in
	sampleTrack->setGroupId(instrument->groupId());
	const auto isBelow = [instrument](const Track* track) {
		for (auto parent = track->parentTrack(); parent != nullptr; parent = parent->parentTrack())
		{
			if (parent == instrument) { return true; }
		}
		return false;
	};
	const auto& views = tcv->trackViews();
	int target = -1;
	for (int i = 0; i < views.size(); ++i)
	{
		if (views[i]->getTrack() == instrument) { target = i + 1; }
		else if (target == i && views[i]->getTrack() != sampleTrack
			&& (isBelow(views[i]->getTrack()) || isRecTrack(views[i]->getTrack()))) { target = i + 1; }
	}
	if (view != nullptr && target >= 0)
	{
		// adjacent moves (like dragging a track)
		for (int j = views.indexOf(view); j > target; --j) { tcv->moveTrackView(view, j - 1); }
	}
	tcv->realignTracks();
	return sampleTrack;
}

} // namespace lmms::gui
