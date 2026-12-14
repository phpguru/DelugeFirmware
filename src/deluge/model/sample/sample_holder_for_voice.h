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

#pragma once

#include "model/sample/sample_holder.h"
#include "processing/sample_slices.h"
#include "util/phase_increment_fine_tuner.h"

class Source;

class SampleHolderForVoice final : public SampleHolder {
public:
	SampleHolderForVoice();
	~SampleHolderForVoice() override;
	void unassignAllClusterReasons(bool beingDestructed = false) override;
	void setCents(int32_t newCents);
	void recalculateFineTuner();
	void claimClusterReasons(bool reversed, int32_t clusterLoadInstruction = CLUSTER_ENQUEUE) override;
	void setTransposeAccordingToSamplePitch(bool minimizeOctaves = false, bool doingSingleCycle = false,
	                                        bool rangeCoversJustOneNote = false, int32_t that_one_note = 0);
	uint32_t getMSecLimit(Source* source);

	/// In samples. 0 means not set.
	uint32_t loopStartPos;
	/// In samples, 0 means no looping active.
	///
	/// Unlike endPos, this may not be beyond the waveform ever!
	uint32_t loopEndPos;

	int16_t transpose;
	int8_t cents;
	/// Whether the loop length should be kept constant when updating the start/end position.
	bool loopLocked;
	PhaseIncrementFineTuner fineTuner;

	Cluster* clustersForLoopStart[kMaxNumClustersLoadedAhead];

	// These two now only exist for loading in data from old files
	uint32_t startMSec;
	uint32_t endMSec;

	[[nodiscard]] uint32_t loopLength() const { return loopEndPos - loopStartPos; }

	/// AUTOSLICE: the owning Source's slice count (0 = off), so the start of every slice stays in RAM. A slice that
	/// isn't loaded yet would start late when a step jumps to it.
	uint8_t sliceCount = 0;
	void releaseSliceClusterReasons(bool freeMemory);
	/// Slice s's playback window in samples: its even share of the region, start moved by Custom 3
	void getSliceBounds(int32_t s, uint32_t* sliceStart, uint32_t* sliceEnd);
	/// Custom 3: how far slice s's start is moved, in samples (negative = earlier). Every step on that slice hears it
	[[nodiscard]] int32_t getSliceStartMove(int32_t s) const {
		return (sliceStartMoves_ != nullptr && s >= 0 && s < deluge::slices::kMaxSlices) ? sliceStartMoves_[s] : 0;
	}
	/// Clamped so the slice keeps some length and never starts before the file (unless loading, when the region
	/// isn't known yet: getSliceBounds() clamps again on use). Returns the move kept
	int32_t setSliceStartMove(int32_t s, int32_t samples, bool clamp = true);
	void clearSliceStartMoves();
	[[nodiscard]] bool hasSliceStartMoves() const;
	/// After a start move: keep the new slice starts in RAM
	void reclaimSliceClusters(bool reversed) { claimSliceClusterReasons(reversed, CLUSTER_ENQUEUE); }

private:
	void claimSliceClusterReasons(bool reversed, int32_t clusterLoadInstruction);
	/// Two Clusters per slice (as many as a start marker holds), made on the external heap only when sliced
	Cluster** sliceClusters_ = nullptr;
	/// One per slice, made on the external heap only once a start is moved
	int32_t* sliceStartMoves_ = nullptr;

protected:
	void sampleBeenSet(bool reversed, bool manuallySelected) override;
};
