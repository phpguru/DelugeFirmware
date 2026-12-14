/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/sample/sample_holder_for_voice.h"
#include "definitions.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "processing/sample_slices.h"
#include "processing/source.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include <algorithm>
#include <cmath>

#include "io/debug/log.h"

SampleHolderForVoice::SampleHolderForVoice() {
	loopStartPos = 0;
	loopEndPos = 0;

	transpose = 0;
	cents = 0;

	loopLocked = false;

	// For backwards compatibility
	startMSec = 0;
	endMSec = 0;

	for (auto& l : clustersForLoopStart) {
		l = nullptr;
	}
}

SampleHolderForVoice::~SampleHolderForVoice() {
	releaseSliceClusterReasons(true);
	// We have to unassign reasons here, even though our parent destructor will call unassignAllReasons() - our
	// overriding of that virtual function won't happen as we've already been destructed!
	for (int32_t l = 0; l < kMaxNumClustersLoadedAhead; l++) {
		if (clustersForLoopStart[l]) {
			audioFileManager.removeReasonFromCluster(*clustersForLoopStart[l], "E247");
		}
	}
}

void SampleHolderForVoice::unassignAllClusterReasons(bool beingDestructed) {
	SampleHolder::unassignAllClusterReasons(beingDestructed);
	releaseSliceClusterReasons(beingDestructed);
	for (int32_t l = 0; l < kMaxNumClustersLoadedAhead; l++) {
		if (clustersForLoopStart[l]) {
			// Happened to me while auto-pilot testing, I think
			audioFileManager.removeReasonFromCluster(*clustersForLoopStart[l], "E320");
			if (!beingDestructed) {
				clustersForLoopStart[l] = nullptr;
			}
		}
	}
}

// Reassesses which Clusters we want to be a "reason" for.
// Ensure there is a sample before you call this.
void SampleHolderForVoice::claimClusterReasons(bool reversed, int32_t clusterLoadInstruction) {

	if (!audioFile) {
		if (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("i030"); // Trying to narrow down E368 that Kevin F got
		}
		return; // No Sample, so no Clusters to claim
	}

	SampleHolder::claimClusterReasons(reversed, clusterLoadInstruction);

	int32_t playDirection = reversed ? -1 : 1;
	int32_t bytesPerSample = ((Sample*)audioFile)->numChannels * ((Sample*)audioFile)->byteDepth;

	int32_t loopStartPlaybackAtSample = reversed ? loopEndPos : loopStartPos;

	if (reversed) { // Don't mix this with the above - we want to keep 0s as 0
		if (loopStartPlaybackAtSample) {
			loopStartPlaybackAtSample--;
		}
	}

	uint32_t duration = getDurationInSamples();
	auto duration_clusters = duration >> Cluster::size_magnitude;
	if (duration_clusters <= kMaxNumClustersLoadedAhead + kNumClustersLoadedAhead) {
		D_PRINTLN("caching whole sample");
		// claim the next few reasons for the sample instead since we can keep it all cached
		uint32_t nextClusterStartByte = startPlaybackAtByte + (2 * Cluster::size);

		claimClusterReasonsForMarker(clustersForLoopStart, nextClusterStartByte, playDirection, clusterLoadInstruction,
		                             kMaxNumClustersLoadedAhead);
	}

	else if (loopStartPlaybackAtSample) {
		int32_t loopStartPlaybackAtByte =
		    ((Sample*)audioFile)->audioDataStartPosBytes + loopStartPlaybackAtSample * bytesPerSample;
		claimClusterReasonsForMarker(clustersForLoopStart, loopStartPlaybackAtByte, playDirection,
		                             clusterLoadInstruction, kNumClustersLoadedAhead);
	}

	// Or if no loop start point now, clear out any reasons we had before
	else {
		for (int32_t l = 0; l < kMaxNumClustersLoadedAhead; l++) {
			if (clustersForLoopStart[l]) {
				audioFileManager.removeReasonFromCluster(*clustersForLoopStart[l], "E246");
				clustersForLoopStart[l] = nullptr;
			}
		}
	}

	claimSliceClusterReasons(reversed, clusterLoadInstruction);
}

// AUTOSLICE: hold the first Clusters of every slice, as a start marker does for its own start
PLACE_SDRAM_TEXT void SampleHolderForVoice::claimSliceClusterReasons(bool reversed, int32_t clusterLoadInstruction) {
	if (sliceCount < 2 || !audioFile) {
		releaseSliceClusterReasons(false);
		return;
	}
	constexpr int32_t kPerSlice = 2;
	if (sliceClusters_ == nullptr) {
		constexpr uint32_t kBytes = sizeof(Cluster*) * kPerSlice * deluge::slices::kMaxSlices;
		sliceClusters_ = static_cast<Cluster**>(GeneralMemoryAllocator::get().allocLowSpeed(kBytes));
		if (sliceClusters_ == nullptr) {
			return; // No memory: slices still play, just maybe late the first time
		}
		std::fill_n(sliceClusters_, kPerSlice * deluge::slices::kMaxSlices, nullptr);
	}

	Sample* sample = static_cast<Sample*>(audioFile);
	int32_t bytesPerSample = sample->numChannels * sample->byteDepth;
	int32_t playDirection = reversed ? -1 : 1;
	for (int32_t i = 0; i < deluge::slices::kMaxSlices; i++) {
		Cluster** clusters = &sliceClusters_[i * kPerSlice];
		if (i >= sliceCount) {
			for (int32_t l = 0; l < kPerSlice; l++) {
				if (clusters[l] != nullptr) {
					audioFileManager.removeReasonFromCluster(*clusters[l], "E931");
					clusters[l] = nullptr;
				}
			}
			continue;
		}
		uint32_t sliceStart;
		uint32_t sliceEnd;
		getSliceBounds(i, &sliceStart, &sliceEnd);
		int64_t startSample = reversed ? static_cast<int64_t>(sliceEnd) - 1 : sliceStart;
		startSample = std::clamp<int64_t>(startSample, 0, std::max<int64_t>(0, sample->lengthInSamples - 1));
		uint32_t startByte = sample->audioDataStartPosBytes + static_cast<uint32_t>(startSample) * bytesPerSample;
		claimClusterReasonsForMarker(clusters, startByte, playDirection, clusterLoadInstruction, kPerSlice);
	}
}

// AUTOSLICE: shortest a slice can get when Custom 3 moves its start later
constexpr int32_t kMinSliceSamples = 64;

void SampleHolderForVoice::getSliceBounds(int32_t s, uint32_t* sliceStart, uint32_t* sliceEnd) {
	int32_t n = std::max<int32_t>(sliceCount, 1);
	deluge::slices::sliceBounds(s, n, startPos, static_cast<uint32_t>(getEndPos()), sliceStart, sliceEnd);
	int32_t move = getSliceStartMove(s);
	if (move != 0) {
		int64_t moved = static_cast<int64_t>(*sliceStart) + move;
		int64_t latest = static_cast<int64_t>(*sliceEnd) - kMinSliceSamples;
		moved = std::min(moved, latest);
		*sliceStart = static_cast<uint32_t>(std::max<int64_t>(moved, 0));
	}
}

PLACE_SDRAM_TEXT int32_t SampleHolderForVoice::setSliceStartMove(int32_t s, int32_t samples, bool clamp) {
	if (s < 0 || s >= deluge::slices::kMaxSlices) {
		return 0;
	}
	if (clamp) {
		// Up to one slice either way, never before the file's first sample
		uint32_t sliceStart;
		uint32_t sliceEnd;
		int32_t n = std::max<int32_t>(sliceCount, 1);
		deluge::slices::sliceBounds(s, n, startPos, static_cast<uint32_t>(getEndPos()), &sliceStart, &sliceEnd);
		int32_t sliceLength = static_cast<int32_t>(sliceEnd - sliceStart);
		int32_t earliest = -std::min<int32_t>(sliceLength, static_cast<int32_t>(sliceStart));
		int32_t latest = std::max<int32_t>(sliceLength - kMinSliceSamples, 0);
		samples = std::clamp<int32_t>(samples, earliest, latest);
	}

	if (sliceStartMoves_ == nullptr) {
		if (samples == 0) {
			return 0;
		}
		constexpr uint32_t kBytes = sizeof(int32_t) * deluge::slices::kMaxSlices;
		sliceStartMoves_ = static_cast<int32_t*>(GeneralMemoryAllocator::get().allocLowSpeed(kBytes));
		if (sliceStartMoves_ == nullptr) {
			return 0;
		}
		std::fill_n(sliceStartMoves_, deluge::slices::kMaxSlices, int32_t{0});
	}
	sliceStartMoves_[s] = samples;
	return samples;
}

PLACE_SDRAM_TEXT void SampleHolderForVoice::clearSliceStartMoves() {
	if (sliceStartMoves_ != nullptr) {
		GeneralMemoryAllocator::get().dealloc(sliceStartMoves_);
		sliceStartMoves_ = nullptr;
	}
}

PLACE_SDRAM_TEXT bool SampleHolderForVoice::hasSliceStartMoves() const {
	if (sliceStartMoves_ == nullptr) {
		return false;
	}
	return std::any_of(sliceStartMoves_, sliceStartMoves_ + deluge::slices::kMaxSlices,
	                   [](int32_t move) { return move != 0; });
}

PLACE_SDRAM_TEXT void SampleHolderForVoice::releaseSliceClusterReasons(bool freeMemory) {
	if (freeMemory) {
		clearSliceStartMoves();
	}
	if (sliceClusters_ == nullptr) {
		return;
	}
	for (int32_t l = 0; l < 2 * deluge::slices::kMaxSlices; l++) {
		if (sliceClusters_[l] != nullptr) {
			audioFileManager.removeReasonFromCluster(*sliceClusters_[l], "E932");
			sliceClusters_[l] = nullptr;
		}
	}
	if (freeMemory) {
		GeneralMemoryAllocator::get().dealloc(sliceClusters_);
		sliceClusters_ = nullptr;
	}
}

void SampleHolderForVoice::setCents(int32_t newCents) {
	cents = newCents;
	recalculateFineTuner();
}

void SampleHolderForVoice::recalculateFineTuner() {
	fineTuner.setup((int32_t)cents * 42949672);
}

uint32_t SampleHolderForVoice::getMSecLimit(Source* source) {
	if (source->repeatMode == SampleRepeatMode::STRETCH) {
		return 9999999;
	}
	else {
		if (!audioFile) {
			return 0;
		}
		else {
			return ((Sample*)audioFile)->getLengthInMSec();
		}
	}
}

void SampleHolderForVoice::setTransposeAccordingToSamplePitch(bool minimizeOctaves, bool doingSingleCycle,
                                                              bool rangeCoversJustOneNote, int32_t that_one_note) {
	((Sample*)audioFile)->workOutMIDINote(doingSingleCycle);
	float midiNote = ((Sample*)audioFile)->midiNote;
	if (midiNote != -1000) {
		float semitones = (float)60 - midiNote;
		int32_t semitonesInt = roundf(semitones);
		int32_t cents = roundf((semitones - semitonesInt) * 100);

		// If it's the only range, minimize the transpose
		if (minimizeOctaves) {
			while (semitonesInt <= -6) {
				semitonesInt += 12;
			}
			while (semitonesInt > 6) {
				semitonesInt -= 12;
			}
		}

		else if (rangeCoversJustOneNote) {
			if (semitonesInt == 60 - that_one_note) {
				if (cents >= -4 && cents <= 4) {
					cents = 0;
					// Uart::println("discarded cents");
				}
			}
		}

		transpose = semitonesInt;
		setCents(cents);
	}
}

void SampleHolderForVoice::sampleBeenSet(bool reversed, bool manuallySelected) {

	neutralPhaseIncrement = ((uint64_t)((Sample*)audioFile)->sampleRate << 24) / kSampleRate;

	uint32_t lengthInSamples = ((Sample*)audioFile)->lengthInSamples;

	// If we're here as a result of the user having manually selected a new file, set up loop points
	if (manuallySelected) {
		clearSliceStartMoves(); // AUTOSLICE: start moves belonged to the old file
		loopStartPos = 0;
		loopEndPos = 0;

		if (((Sample*)audioFile)->fileLoopEndSamples && ((Sample*)audioFile)->fileLoopEndSamples <= lengthInSamples) {

			int32_t loopLength = ((Sample*)audioFile)->fileLoopEndSamples - ((Sample*)audioFile)->fileLoopStartSamples;

			int32_t lengthAfterLoop = lengthInSamples - ((Sample*)audioFile)->fileLoopEndSamples;

			if (loopLength >= lengthAfterLoop) {
				endPos = ((Sample*)audioFile)->fileLoopEndSamples;
			}
			else {
				loopEndPos = ((Sample*)audioFile)->fileLoopEndSamples;
			}

			// Grab loop start from file too, if it's not erroneously late
			if (((Sample*)audioFile)->fileLoopStartSamples < lengthInSamples
			    && (!((Sample*)audioFile)->fileLoopEndSamples
			        || ((Sample*)audioFile)->fileLoopStartSamples < ((Sample*)audioFile)->fileLoopEndSamples)) {
				loopStartPos =
				    ((Sample*)audioFile)->fileLoopStartSamples; // If it's 0, that'll translate to meaning no loop start
				                                                // pos, which is exactly what we want in that case
			}
		}
	}

	// Or if not manually selected
	else {

		// Prior to V2.1.x, sample markers were stored as milliseconds. Try loading those now. Note - V2.1.x did still
		// write these values in addition to the new, sample-based ones, for backward compatibility. But we have to 100%
		// ignore these, cos it seems they were sometimes written incorrectly!
		if (song_firmware_version < FirmwareVersion::official({2, 1, 0, "beta"})) {

			bool convertedMSecValues = false;

			// Convert old MSec values, loaded from old song files, to samples. Can only do this now that we know the
			// sample rate
			if (startMSec) {
				if (!startPos) {
					startPos = (uint64_t)startMSec * ((Sample*)audioFile)->sampleRate / 1000;
					convertedMSecValues = true;
				}
				startMSec = 0;
			}
			if (endMSec) {
				if ((!endPos || endPos == lengthInSamples)) { // && endMSec > startMSec) {
					endPos = (uint64_t)endMSec * ((Sample*)audioFile)->sampleRate / 1000;
					if (endPos > lengthInSamples && endPos <= lengthInSamples + 45) {
						endPos = lengthInSamples;
					}
					convertedMSecValues = true;
				}
				endMSec = 0;
			}

			if (convertedMSecValues && reversed) {
				int32_t oldStartPos = startPos;
				startPos = lengthInSamples - endPos;
				endPos = lengthInSamples - oldStartPos;

				if (startPos < 0) {
					startPos = 0;
				}
			}
		}

		// Check for illegal values - we could have a problem if an audio file got replaced with a shorter one
		if (loopEndPos > ((Sample*)audioFile)->lengthInSamples) {
			loopEndPos = 0;
		}
		if (loopStartPos > ((Sample*)audioFile)->lengthInSamples) {
			loopStartPos = 0;
		}

		if (loopEndPos && loopStartPos >= loopEndPos) {
			loopStartPos = 0; // It's arbitrary which one we set to 0
		}
	}
}
