// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include <SDL.h>

#include "common/input.h"
#include "input_common/drivers/renhdrum/renhdrum_loader.h"

namespace InputCommon::RenHDrum {

// Drives one wired DualSense (or DualSense Edge) through its haptic voice coils with renhdrum.dll.
// One instance per SDL joystick, created when the "Enable HD rumble" setting is on, the library is
// available and the device is a Sony DualSense. Only the wired 4-channel USB audio endpoint carries
// the two voice coils, which play the game's low and high notes as audio; a Bluetooth pad never
// opens that endpoint and keeps the standard rumble. Nothing else of the library is used (no
// speaker, no triggers, no extra layers), so what the game sends is what the pad plays.
class RenHDrumPad {
public:
    // Frames of 4-channel audio handed to the DualSense in one piece.
    static constexpr int AudioChunkFrames = 256;

    // Returns nullptr when the device is unsupported or the library cannot drive it.
    [[nodiscard]] static std::unique_ptr<RenHDrumPad> Create(SDL_Joystick* joystick);

    RenHDrumPad(const RenHDrumPad&) = delete;
    RenHDrumPad& operator=(const RenHDrumPad&) = delete;

    ~RenHDrumPad();

    // True while the 4-channel audio endpoint is open and the voice coils are driven.
    [[nodiscard]] bool IsStreaming() const {
        return audio_dsp.load(std::memory_order_acquire) != nullptr;
    }

    // Hands one half of the emulated controller's vibration to the voice coils. Returns false while
    // the audio endpoint is not open, in which case the caller keeps the standard rumble path.
    bool Push(bool is_right, const Common::Input::VibrationStatus& vibration, std::int64_t now_us);

    // Periodic housekeeping: endpoint retries, endpoint supervision and the idle stop. Must run on
    // the thread that pumps SDL events, outside the joystick map lock.
    void Maintain(SDL_Joystick* joystick, std::int64_t now_us);

    // Stops HD rumble on this pad: audio stream and synthesizer are released.
    void Cleanup();

    [[nodiscard]] static std::int64_t NowMicroseconds();

    // True while at least one pad is driven by the library, so the pump can skip its work.
    [[nodiscard]] static bool AnyActive();

private:
    RenHDrumPad() = default;

    // Stops the actuators when nothing drives them any more. The synthesizer holds its last target,
    // so a game closing mid-vibration, crashing or pausing would otherwise keep buzzing.
    void Silence();

    // DualSense voice coils: 4-channel 48 kHz float stream on the controller's own USB endpoint.
    bool EnsureAudio(SDL_Joystick* joystick, std::int64_t now_us);
    void CloseAudio();
    void FillAudio(Uint8* stream, int len);

    static void SDLCALL AudioCallback(void* userdata, Uint8* stream, int len);

    std::mutex mutex;

    RenHdcDualSenseDsp* dualsense{};

    // Last time a vibration was handed to the synthesizer; zero once the pad has been silenced.
    std::atomic<std::int64_t> last_push_us{};

    // Audio state. audio_dsp is atomic because the callback reads it without taking the lock.
    std::atomic<RenHdcDualSenseDsp*> audio_dsp{};
    SDL_AudioDeviceID audio_device{};
    std::string device_name;
    std::array<float, AudioChunkFrames * 4> audio_chunk{};
    std::int64_t next_open_us{};
    int open_attempts{};
    std::int64_t next_verify_us{};
};

} // namespace InputCommon::RenHDrum
