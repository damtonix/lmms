/*
 * LiveRecorder.cpp - Custom (PtH-LMMS), EXPERIMENTAL: record the audio input onto an armed sample track
 *                    while the song plays, with live monitoring through the track
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include "LiveRecorder.h"

#include <algorithm>
#include <cmath>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

namespace
{
constexpr f_cnt_t ChunkFrames = 1 << 16;
constexpr f_cnt_t MonitorFifoFrames = 1 << 14;

// monitor FIFO (engine thread only): the input arrives in blocks that need not match the period
SampleFrame s_fifo[MonitorFifoFrames];
f_cnt_t s_fifoRead = 0;
f_cnt_t s_fifoFill = 0;

std::atomic<int> s_manualOffsetMs{0};
}

std::atomic<const Track*> LiveRecorder::s_armed{nullptr};
std::atomic<bool> LiveRecorder::s_monitoring{true};
std::atomic<bool> LiveRecorder::s_recording{false};
std::atomic<long> LiveRecorder::s_deviceLatency{-1};
std::vector<std::unique_ptr<SampleFrame[]>> LiveRecorder::s_chunks;
f_cnt_t LiveRecorder::s_recorded = 0;
std::vector<LiveRecorder::Segment> LiveRecorder::s_segments;
double LiveRecorder::s_expectedTick = -1;
std::vector<SampleFrame> LiveRecorder::s_monitorBlock;
f_cnt_t LiveRecorder::s_monitorFrames = 0;


void LiveRecorder::setArmedTrack(const Track* track)
{
	const auto guard = Engine::audioEngine()->requestChangesGuard();
	s_armed = track;
}


bool LiveRecorder::captureAvailable()
{
	const auto dev = Engine::audioEngine()->audioDev();
	return dev != nullptr && dev->supportsCapture();
}


int LiveRecorder::manualOffsetMs()
{
	return s_manualOffsetMs;
}


void LiveRecorder::setManualOffsetMs(int ms)
{
	s_manualOffsetMs = ms;
}


f_cnt_t LiveRecorder::latencyFrames()
{
	const auto engine = Engine::audioEngine();
	const f_cnt_t period = engine->framesPerPeriod();
	// the engine outputs one period late (double buffer); the device adds its input and output buffering
	long device = s_deviceLatency;
	if (device < 0) { device = 2 * static_cast<long>(period); }
	const long manual = std::lround(s_manualOffsetMs * static_cast<double>(engine->outputSampleRate()) / 1000.0);
	return static_cast<f_cnt_t>(std::max<long>(0, static_cast<long>(period) + device + manual));
}


void LiveRecorder::start()
{
	const auto guard = Engine::audioEngine()->requestChangesGuard();
	s_chunks.clear();
	// about 3 minutes in advance, more chunks are added while recording
	const auto sr = Engine::audioEngine()->outputSampleRate();
	const auto preallocate = static_cast<std::size_t>(sr * 180 / ChunkFrames + 1);
	for (std::size_t i = 0; i < preallocate; ++i) { s_chunks.emplace_back(new SampleFrame[ChunkFrames]); }
	s_recorded = 0;
	s_segments.clear();
	s_expectedTick = -1;
	s_recording = true;
}


LiveRecorder::Take LiveRecorder::stop()
{
	Take take;
	const auto guard = Engine::audioEngine()->requestChangesGuard();
	s_recording = false;
	take.stream.resize(s_recorded);
	for (f_cnt_t done = 0, chunk = 0; done < s_recorded; ++chunk)
	{
		const f_cnt_t n = std::min(ChunkFrames, s_recorded - done);
		std::copy_n(s_chunks[chunk].get(), n, take.stream.begin() + done);
		done += n;
	}
	take.segments = std::move(s_segments);
	take.latencyFrames = latencyFrames();
	take.sampleRate = Engine::audioEngine()->outputSampleRate();
	s_chunks.clear();
	s_segments.clear();
	s_recorded = 0;
	return take;
}


void LiveRecorder::append(const SampleFrame* frames, f_cnt_t count)
{
	while (count > 0)
	{
		const auto chunk = static_cast<std::size_t>(s_recorded / ChunkFrames);
		const f_cnt_t offset = s_recorded % ChunkFrames;
		if (chunk >= s_chunks.size()) { s_chunks.emplace_back(new SampleFrame[ChunkFrames]); }
		const f_cnt_t n = std::min(count, ChunkFrames - offset);
		std::copy_n(frames, n, s_chunks[chunk].get() + offset);
		frames += n;
		count -= n;
		s_recorded += n;
	}
}


void LiveRecorder::processPeriod()
{
	const auto engine = Engine::audioEngine();
	const f_cnt_t period = engine->framesPerPeriod();
	const SampleFrame* input = engine->inputBuffer();
	const f_cnt_t inputFrames = engine->inputBufferFrames();

	// monitoring: through a small FIFO, one period per period
	if (s_armed.load() != nullptr && s_monitoring)
	{
		for (f_cnt_t i = 0; i < inputFrames; ++i)
		{
			if (s_fifoFill == MonitorFifoFrames) { s_fifoRead = (s_fifoRead + 1) % MonitorFifoFrames; --s_fifoFill; }
			s_fifo[(s_fifoRead + s_fifoFill) % MonitorFifoFrames] = input[i];
			++s_fifoFill;
		}
		// keep the delay small: drop the oldest frames when the FIFO runs ahead
		while (s_fifoFill > 3 * period) { s_fifoRead = (s_fifoRead + 1) % MonitorFifoFrames; --s_fifoFill; }
		if (s_monitorBlock.size() < static_cast<std::size_t>(period)) { s_monitorBlock.resize(period); }
		const f_cnt_t n = std::min(period, s_fifoFill);
		for (f_cnt_t i = 0; i < n; ++i)
		{
			s_monitorBlock[i] = s_fifo[s_fifoRead];
			s_fifoRead = (s_fifoRead + 1) % MonitorFifoFrames;
		}
		s_fifoFill -= n;
		std::fill(s_monitorBlock.begin() + n, s_monitorBlock.begin() + period, SampleFrame{});
		s_monitorFrames = n;
	}
	else
	{
		s_monitorFrames = 0;
		s_fifoFill = 0;
	}

	// recording
	if (!s_recording || s_armed.load() == nullptr) { return; }
	const auto song = Engine::getSong();
	if (song->isExporting() || !song->periodPlaying() || song->playMode() != Song::PlayMode::Song) { return; }

	const double tick = song->periodStartTick();
	if (s_segments.empty() || std::abs(tick - s_expectedTick) > 1.0)
	{
		// first period, or the song jumped (loop, click into the timeline): a new segment
		s_segments.push_back({tick, s_recorded});
	}
	s_expectedTick = tick + period / static_cast<double>(Engine::framesPerTick());
	append(input, inputFrames);
}


bool LiveRecorder::addMonitor(const Track* track, SampleFrame* buffer, f_cnt_t frames)
{
	if (s_monitorFrames == 0 || track == nullptr || track != s_armed.load() || !s_monitoring) { return false; }
	const f_cnt_t n = std::min(frames, static_cast<f_cnt_t>(s_monitorBlock.size()));
	for (f_cnt_t i = 0; i < n; ++i) { buffer[i] += s_monitorBlock[i]; }
	return true;
}

} // namespace lmms
