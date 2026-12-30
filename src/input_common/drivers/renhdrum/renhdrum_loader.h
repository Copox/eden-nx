// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <cstdint>

#include "input_common/drivers/renhdrum/renhdrum_abi.h"

namespace InputCommon::RenHDrum {

// Function table of the loaded library. Every entry is null when the library is missing, too old
// or lacks a required symbol, so callers must check IsAvailable() (or the Has*() helpers) before
// using one.
struct Api {
    std::uint32_t (*version)() = nullptr;

    // Wired DualSense voice coils through the controller's 4-channel USB audio device. The
    // synthesizer only renders the coils when the speaker stays off (see renhdrum_pad.cpp).
    RenHdcDualSenseDsp* (*ds_dsp_create)(std::int32_t volume_percent, bool crisp_notes) = nullptr;
    void (*ds_dsp_destroy)(RenHdcDualSenseDsp*) = nullptr;
    std::int32_t (*ds_dsp_set_half_target)(RenHdcDualSenseDsp*, bool is_right, float amp_low,
                                           float freq_low, float amp_high,
                                           float freq_high) = nullptr;
    std::int32_t (*ds_dsp_fill_f32)(RenHdcDualSenseDsp*, float* out_interleaved_4ch,
                                    std::size_t frame_count) = nullptr;

    // Optional: speaker level of the synthesizer (0 turns it off). Called with 0 so nothing but
    // the voice coils is ever driven.
    std::int32_t (*ds_dsp_set_speaker)(RenHdcDualSenseDsp*, std::int32_t percent) = nullptr;

    [[nodiscard]] bool HasDualSense() const {
        return ds_dsp_create != nullptr && ds_dsp_destroy != nullptr &&
               ds_dsp_set_half_target != nullptr && ds_dsp_fill_f32 != nullptr;
    }

    [[nodiscard]] bool HasSpeakerSetter() const {
        return ds_dsp_set_speaker != nullptr;
    }
};

// Loads the library on first use. Returns an all-null table when it is absent, too old, or lacks a
// required symbol, which simply leaves HD rumble off.
[[nodiscard]] const Api& Get();

[[nodiscard]] bool IsAvailable();

[[nodiscard]] std::uint32_t Version();

} // namespace InputCommon::RenHDrum
