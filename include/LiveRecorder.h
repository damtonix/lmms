/*
 * LiveRecorder.h - Custom (PtH-LMMS), EXPERIMENTAL: record the audio input onto an armed sample track
 *                  while the song plays, with live monitoring through the track
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * To remove the feature: delete LiveRecorder.* and LiveRecordingGui.*, and the lines marked
 * "Custom (live recording)" (see PTH-LMMS.md, section "Live-Aufnahme").
 */

#ifndef LMMS_LIVE_RECORDER_H
#define LMMS_LIVE_RECORDER_H

#include <atomic>
#include <memory>
#include <vector>

#include "lmms_export.h"
#include "LmmsTypes.h"
#include "SampleFrame.h"

namespace lmms
{

class InstrumentTrack;
class Track;

class LMMS_EXPORT LiveRecorder
{
public:
	//! one continuous run of the song (a loop jump starts the next one)
	struct Segment
	{
		double songStartTick;   //!< song position of the first frame (render time)
		f_cnt_t streamStart;    //!< index into the recorded input stream (render time)
	};

	//! what was recorded between start() and stop()
	struct Take
	{
		std::vector<SampleFrame> stream;    //!< the whole input, in the order it arrived
		std::vector<Segment> segments;
		f_cnt_t latencyFrames = 0;          //!< the input of render time t is at stream index t + latency
		sample_rate_t sampleRate = 0;
	};

	//! Custom (synth recording): what is recorded when an instrument track is armed
	enum class SynthTap
	{
		Raw,        //!< the instrument output, before the track's volume/pan and effects
		TrackFx,    //!< what the track sends to its mixer channel (volume/pan + track effects)
		Mixer       //!< the output of the track's mixer channel (mixer effects + fader, includes other senders)
	};

	// --- GUI thread ---
	//! a sample track (records the audio input) or an instrument track (records its synth)
	static void setArmedTrack(const Track* track, InstrumentTrack* instrument = nullptr);
	static bool armedIsInstrument() { return s_armedInstrument.load() != nullptr; }
	static void setSynthTap(SynthTap tap) { s_synthTap = static_cast<int>(tap); }
	static SynthTap synthTap() { return static_cast<SynthTap>(s_synthTap.load()); }
	static const Track* armedTrack() { return s_armed.load(); }
	static void setMonitoring(bool on) { s_monitoring = on; }
	static bool monitoring() { return s_monitoring; }
	static bool captureAvailable();
	//! start collecting the input (only while the song plays in song mode)
	static void start();
	static bool isRecording() { return s_recording; }
	//! stop and hand out what was recorded
	static Take stop();
	//! total round trip latency in frames (device estimate + manual offset)
	static f_cnt_t latencyFrames();
	static int manualOffsetMs();
	static void setManualOffsetMs(int ms);

	// --- audio device ---
	//! round trip latency reported by the device (input + output), -1 = unknown (estimated from the period size)
	static void setDeviceLatencyFrames(long frames) { s_deviceLatency = frames; }
	//! Custom (monitor sync): input latency alone, -1 = unknown (estimated as one period)
	static void setDeviceInputLatencyFrames(long frames) { s_deviceInputLatency = frames; }

	// --- Custom (monitor sync): while the input is monitored, everything else is delayed by the monitoring
	//     delay, so that the monitored input (e.g. a TB-03) sounds together with the beat ---
	static void setMonitorSync(bool on) { s_monitorSync = on; }
	static bool monitorSync() { return s_monitorSync; }
	static void setMonitorSyncOffsetMs(int ms) { s_monitorSyncOffsetMs = ms; }
	static int monitorSyncOffsetMs() { return s_monitorSyncOffsetMs; }
	//! the current delay of everything except the monitored input, 0 = off (computed every period)
	static f_cnt_t syncDelayFrames() { return s_syncDelay.load(std::memory_order_relaxed); }
	//! the bus of this track carries the monitored input (it delays only its own clips, not the input)
	static bool isMonitoredTrack(const Track* track)
	{
		return track != nullptr && track == s_armed.load() && s_monitoring && s_armedInstrument.load() == nullptr;
	}
	static constexpr f_cnt_t MaxSyncDelay = 16384;

	// --- audio engine thread ---
	//! once per period, after Song::processNextBuffer (engine change mutex is held)
	static void processPeriod();
	//! add the monitored input to the buffer of the bus of this track; true if something was added
	static bool addMonitor(const Track* track, SampleFrame* buffer, f_cnt_t frames);
	//! Custom (synth recording): signal of a track's bus (raw before volume/pan, or what goes to the mixer)
	static void tapTrack(const Track* track, SynthTap point, const float* left, const float* right, f_cnt_t frames);
	static void tapTrack(const Track* track, SynthTap point, const SampleFrame* frames, f_cnt_t count);
	//! Custom (synth recording): output of a mixer channel after its effects, before the fader (gain)
	static void tapMixerChannel(int channel, const float* left, const float* right, f_cnt_t frames, float gain);

private:
	static void append(const SampleFrame* frames, f_cnt_t count);
	static void flushTap();

	static std::atomic<const Track*> s_armed;
	static std::atomic<InstrumentTrack*> s_armedInstrument;
	static std::atomic<int> s_synthTap;
	static std::atomic<bool> s_monitoring;
	static std::atomic<bool> s_recording;
	static std::atomic<long> s_deviceLatency;
	static std::atomic<long> s_deviceInputLatency;
	static std::atomic<bool> s_monitorSync;
	static std::atomic<int> s_monitorSyncOffsetMs;
	static std::atomic<f_cnt_t> s_syncDelay;

	// engine thread only (and the GUI under the engine's change mutex)
	static std::vector<std::unique_ptr<SampleFrame[]>> s_chunks;
	static f_cnt_t s_recorded;
	static std::vector<Segment> s_segments;
	static double s_expectedTick;
	static std::vector<SampleFrame> s_monitorBlock;
	static f_cnt_t s_monitorFrames;
};

} // namespace lmms

#endif // LMMS_LIVE_RECORDER_H
