// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2026 Three-Dola
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>

// Declarations of the RenHDrum C ABI (https://github.com/trzz1214/RenHDrum), mirroring the parts of
// include/renhdrum.h the wired DualSense driver uses. Nothing is linked against the library: it is
// opened at run time, so only the types the input driver needs are declared here.

namespace InputCommon::RenHDrum {

// Opaque handles owned by renhdrum.dll.
struct RenHdcEngine;
struct RenHdcDualSenseDsp;

// Effective transmission settings of one engine (renhdrum_engine_apply_settings). The DualSense
// audio path feeds the synthesizer directly and never creates an engine; the struct is kept so the
// layout stays pinned to the header the driver was validated against.
struct RenHdcSettings {
    bool enabled;
    std::int32_t usb_interval_ms;
    std::int32_t bluetooth_level;
    bool usb_auto_slow;
    bool sync_to_input;
    bool click_pulse;
    bool sync_bluetooth;
    bool usb_no_queue;
    std::int32_t usb_pause_ms;
    bool envelope_5ms;
    bool frequency_in_packet;
    bool frequency_both_bands;
    bool bt_after_input;
    bool crisp_notes;
    bool bt_crisp_notes;
    bool bt_fast;
};

// Host configuration, resolved into RenHdcSettings by renhdrum_settings_resolve_pure.
struct RenHdcConfig {
    bool enable_hd_rumble;
    std::int32_t hd_rumble_usb_interval_ms;
    std::int32_t hd_rumble_bluetooth_level;
    bool hd_rumble_usb_auto_slow;
    bool hd_rumble_experimental_usb_no_queue;
    bool hd_rumble_experimental_envelope_5ms;
    bool hd_rumble_experimental_frequency_in_packet;
    bool hd_rumble_experimental_frequency_both_bands;
    bool hd_rumble_experimental_bt_after_input;
    bool hd_rumble_experimental_bt_fast;
    bool hd_rumble_experimental_crisp_notes;
    bool hd_rumble_experimental_bt_crisp_notes;
    bool hd_rumble_experimental_sync_to_input;
    bool hd_rumble_experimental_click_pulse;
    bool hd_rumble_experimental_sync_bluetooth;
    bool hd_rumble_sync_auto_slow;
    float strong_rumble;
    float weak_rumble;
    bool enable_rumble;
    bool enable_adaptive_triggers;
    bool enable_dualsense_haptics;
    std::int32_t dualsense_haptics_volume;
    bool dualsense_crisp_notes;
    bool dualsense_bt_crisp_notes;
    bool dualsense_hd_haptics_off;
    bool xbox_trigger_rumble_off;
};

// Newest library this driver was validated against: RenHDrum 0.9.0 (RENHDRUM_VERSION 0x000900).
inline constexpr std::uint32_t ValidatedVersion = 0x000900;

// Oldest library the driver accepts. The C ABI has been additive since 0.5.0, but the DualSense
// path is only tested against 0.9.0 and a host built from the 0.9.0 header must not run on an
// older DLL, so the minimum matches the validated header.
inline constexpr std::uint32_t MinimumVersion = 0x000900;

// Guards against this header drifting away from include/renhdrum.h.
static_assert(sizeof(RenHdcSettings) == 32, "RenHdcSettings no longer matches include/renhdrum.h");
static_assert(sizeof(RenHdcConfig) == 48, "RenHdcConfig no longer matches include/renhdrum.h");

} // namespace InputCommon::RenHDrum
