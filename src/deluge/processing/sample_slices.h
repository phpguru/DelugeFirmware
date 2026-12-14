/*
 * Copyright © 2026 thisisbribery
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

// AUTOSLICE: osc 1's sample region is split evenly into N slices, and the start offset param (Custom 2) picks the
// slice. Nothing is chopped: each note just plays from its slice's start to its slice's end.
//
// The slice is read from the param as a position in the sample, so a step locked to slice 9 of 16 plays slice 5 of
// 8 after a reslice (the same part of the audio). One full sample length is 2^30 in the param's final value (as the
// start offset reads it), and the preset value is twice the final value.

#pragma once

#include <cstdint>

class Sound;

namespace deluge::slices {

constexpr int32_t kMaxSlices = 64;
constexpr int32_t kDefaultSlices = 16;

/// The slice (0 to n-1) a final param value points at. Wraps, so a negative value counts back from the end
[[gnu::always_inline]] inline int32_t sliceFromFinal(int32_t finalValue, int32_t n) {
	uint32_t position = static_cast<uint32_t>(finalValue) & ((1u << 30) - 1);
	return static_cast<int32_t>((static_cast<uint64_t>(position) * static_cast<uint32_t>(n)) >> 30);
}

/// The slice a preset (knob / automation) value points at
inline int32_t sliceFromPreset(int32_t presetValue, int32_t n) {
	return sliceFromFinal(presetValue >> 1, n);
}

/// The preset value just past the start of slice s of n (by 1/256 of the sample, under half the narrowest slice), so
/// rounding never lands on a neighbour and a reslice keeps slice starts lined up (slice 9 of 16 = slice 5 of 8)
inline int32_t presetForSlice(int32_t s, int32_t n) {
	int64_t finalValue = ((static_cast<int64_t>(s)) << 30) / n + ((1 << 30) >> 8);
	return static_cast<int32_t>(finalValue * 2);
}

/// Slice s of n of the region [regionStart, regionEnd), in samples
inline void sliceBounds(int32_t s, int32_t n, uint32_t regionStart, uint32_t regionEnd, uint32_t* sliceStart,
                        uint32_t* sliceEnd) {
	uint64_t length = regionEnd > regionStart ? regionEnd - regionStart : 0;
	*sliceStart = regionStart + static_cast<uint32_t>((length * s) / n);
	*sliceEnd = regionStart + static_cast<uint32_t>((length * (s + 1)) / n);
}

/// While the UI retriggers a held step or audition pad, the slice it wants heard. A held step's lock isn't the
/// param's current value (that's the playhead's), so the voice can't read it from the param.
inline const Sound* auditionSound = nullptr;
inline int32_t auditionSlice = -1;

} // namespace deluge::slices
