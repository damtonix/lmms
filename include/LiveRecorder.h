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

	// --- GUI thread ---
	static void setArmedTrack(const Track* track);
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

	// --- audio engine thread ---
	//! once per period, after Song::processNextBuffer (engine change mutex is held)
	static void processPeriod();
	//! add the monitored input to the buffer of the bus of this track; true if something was added
	static bool addMonitor(const Track* track, SampleFrame* buffer, f_cnt_t frames);

private:
	static void append(const SampleFrame* frames, f_cnt_t count);

	static std::atomic<const Track*> s_armed;
	static std::atomic<bool> s_monitoring;
	static std::atomic<bool> s_recording;
	static std::atomic<long> s_deviceLatency;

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
