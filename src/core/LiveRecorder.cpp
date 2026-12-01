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
#include <cstdint>
#include <iterator>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

namespace
{
constexpr f_cnt_t ChunkFrames = 1 << 16;

// Monitor FIFO (engine thread only). The input device may run on its own clock (e.g. a USB synth as input,
// the headphones on another device) and arrives in blocks that need not match the period. Instead of
// dropping frames or inserting silence (crackles), the FIFO is read with a slightly adjusted rate
// (cubic interpolation) that keeps its fill level at a target.
constexpr std::uint64_t RingFrames = 1 << 15;
SampleFrame s_ring[RingFrames];
std::uint64_t s_written = 0;    // absolute number of frames written
double s_readPos = 0;           // absolute read position (fractional)
bool s_primed = false;
double s_avgFill = 0;
f_cnt_t s_maxChunk = 0;         // largest input block seen since monitoring started

constexpr double FillSmoothing = 0.02;  // EMA of the fill level per period
constexpr double RateGain = 1e-5;       // rate change per frame of fill error
constexpr double MaxRateDeviation = 0.005;

void resetMonitorFifo()
{
	s_written = 0;
	s_readPos = 0;
	s_primed = false;
	s_avgFill = 0;
	s_maxChunk = 0;
	std::fill(std::begin(s_ring), std::end(s_ring), SampleFrame{});
}

const SampleFrame& ringAt(std::int64_t index)
{
	return s_ring[static_cast<std::uint64_t>(index) % RingFrames];
}

float hermite(float xm1, float x0, float x1, float x2, float t)
{
	const float c1 = 0.5f * (x1 - xm1);
	const float c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2;
	const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
	return ((c3 * t + c2) * t + c1) * t + x0;
}

bool s_fifoActive = false;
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

	// monitoring: through the drift compensating FIFO, one period per period
	if (s_armed.load() != nullptr && s_monitoring)
	{
		if (!s_fifoActive) { resetMonitorFifo(); s_fifoActive = true; }
		for (f_cnt_t i = 0; i < inputFrames; ++i) { s_ring[s_written++ % RingFrames] = input[i]; }
		s_maxChunk = std::max(s_maxChunk, inputFrames);
		// enough to bridge the irregular arrival of the input blocks, plus one period of reserve
		const double target = static_cast<double>(period + std::max(s_maxChunk, period));
		const double written = static_cast<double>(s_written);
		double fill = written - s_readPos;
		// far too full (the input clock is off by more than the rate control can follow): jump back to the
		// target, crossfading from the old position over this period
		double fadeFrom = -1;
		if (s_primed && fill > target + std::max<double>(4.0 * period, 2048.0))
		{
			fadeFrom = s_readPos;
			s_readPos = written - target;
			fill = target;
			s_avgFill = target;
		}
		if (!s_primed && fill >= target)
		{
			s_primed = true;
			s_avgFill = fill;
		}

		if (s_monitorBlock.size() < static_cast<std::size_t>(period)) { s_monitorBlock.resize(period); }
		const auto readAt = [](double pos) {
			const auto index = static_cast<std::int64_t>(std::floor(pos));
			const auto t = static_cast<float>(pos - static_cast<double>(index));
			const SampleFrame& a = ringAt(std::max<std::int64_t>(0, index - 1));
			const SampleFrame& b = ringAt(index);
			const SampleFrame& c = ringAt(index + 1);
			const SampleFrame& d = ringAt(index + 2);
			return SampleFrame(hermite(a[0], b[0], c[0], d[0], t), hermite(a[1], b[1], c[1], d[1], t));
		};
		bool produced = false;
		if (s_primed)
		{
			s_avgFill += FillSmoothing * (fill - s_avgFill);
			const double ratio = 1.0
				+ std::clamp((s_avgFill - target) * RateGain, -MaxRateDeviation, MaxRateDeviation);
			if (s_readPos + period * ratio + 3.0 <= written)
			{
				for (f_cnt_t i = 0; i < period; ++i)
				{
					s_monitorBlock[i] = readAt(s_readPos);
					if (fadeFrom >= 0)
					{
						const float in = static_cast<float>(i) / period;
						s_monitorBlock[i] = s_monitorBlock[i] * in + readAt(fadeFrom) * (1.f - in);
						fadeFrom += ratio;
					}
					s_readPos += ratio;
				}
				produced = true;
			}
			else { s_primed = false; } // underrun: wait until the target is reached again
		}
		if (!produced) { std::fill(s_monitorBlock.begin(), s_monitorBlock.begin() + period, SampleFrame{}); }
		s_monitorFrames = produced ? period : 0;
	}
	else
	{
		s_monitorFrames = 0;
		s_fifoActive = false;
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
