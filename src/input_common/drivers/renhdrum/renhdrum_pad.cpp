// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>

#include <SDL.h>

#include "common/logging.h"
#include "input_common/drivers/renhdrum/renhdrum_pad.h"

namespace InputCommon::RenHDrum {
namespace {

std::atomic<int> g_active_pads{0};

constexpr Uint16 SonyVendorId = 0x054C;

// The DualSense exposes its two haptic voice coils as the last two channels of a 4-channel 48 kHz
// float endpoint, and only over a wired USB connection.
constexpr int AudioChannels = 4;
constexpr int AudioSampleRate = 48000;
constexpr int AudioBytesPerFrame = AudioChannels * static_cast<int>(sizeof(float));
constexpr Uint16 AudioBufferFrames = 1024;
constexpr int AudioFastAttempts = 10;
constexpr std::int64_t AudioFastRetryUs = 2'000'000;
constexpr std::int64_t AudioSlowRetryUs = 5'000'000;
constexpr std::int64_t AudioVerifyUs = 5'000'000;

// Fixed voice-coil tuning: the full strength of the library, with each note accented.
constexpr std::int32_t DualSenseVolumePercent = 100;
constexpr bool DualSenseCrispNotes = true;

// No sample for this long means nothing drives the pad any more (game closed, crashed or paused);
// the synthesizer holds its last target, so the actuators have to be stopped explicitly.
constexpr std::int64_t IdleSilenceUs = 100'000;

constexpr bool IsDualSenseProduct(Uint16 product_id) {
    return product_id == 0x0CE6 || // DualSense
           product_id == 0x0DF2;   // DualSense Edge
}

// Audio endpoints already used by another pad, so two DualSense pads never share one endpoint.
std::mutex g_audio_devices_mutex;
std::set<SDL_AudioDeviceID> g_audio_devices;

[[nodiscard]] bool ClaimAudioDevice(SDL_AudioDeviceID device) {
    std::scoped_lock lock{g_audio_devices_mutex};

    return g_audio_devices.insert(device).second;
}

void ReleaseAudioDevice(SDL_AudioDeviceID device) {
    std::scoped_lock lock{g_audio_devices_mutex};

    g_audio_devices.erase(device);
}

void InitAudioSubsystem() {
    static std::once_flag once;

    std::call_once(once, [] {
        // SDL audio is started once and never stopped: tearing it down while a pad disappears runs
        // SDL's device-lost work on freed state.
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            LOG_WARNING(Input, "[RenHDrum] SDL audio subsystem unavailable: {}", SDL_GetError());
        }
    });
}

[[nodiscard]] bool IsDualSenseEndpoint(const char* name) {
    if (name == nullptr) {
        return false;
    }

    return std::strstr(name, "DualSense") != nullptr ||
           std::strstr(name, "Wireless Controller") != nullptr;
}

// True while the endpoint we opened still exists and plays: the device may vanish while the pad
// stays connected, in which case the standard rumble takes over again.
[[nodiscard]] bool AudioEndpointAlive(SDL_AudioDeviceID device, const std::string& name) {
    if (SDL_GetAudioDeviceStatus(device) != SDL_AUDIO_PLAYING) {
        return false;
    }

    const int device_count = SDL_GetNumAudioDevices(0);

    for (int index = 0; index < device_count; ++index) {
        const char* current = SDL_GetAudioDeviceName(index, 0);

        if (current != nullptr && name == current) {
            return true;
        }
    }

    return false;
}

} // Anonymous namespace

std::int64_t RenHDrumPad::NowMicroseconds() {
    using namespace std::chrono;

    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

bool RenHDrumPad::AnyActive() {
    return g_active_pads.load(std::memory_order_relaxed) > 0;
}

std::unique_ptr<RenHDrumPad> RenHDrumPad::Create(SDL_Joystick* joystick) {
    if (joystick == nullptr || !IsAvailable()) {
        return nullptr;
    }

    const Api& api = Get();

    if (!api.HasDualSense()) {
        return nullptr;
    }

    const Uint16 vendor_id = SDL_JoystickGetVendor(joystick);
    const Uint16 product_id = SDL_JoystickGetProduct(joystick);

    if (vendor_id != SonyVendorId || !IsDualSenseProduct(product_id)) {
        return nullptr;
    }

    RenHdcDualSenseDsp* dsp = api.ds_dsp_create(DualSenseVolumePercent, DualSenseCrispNotes);

    if (dsp == nullptr) {
        LOG_DEBUG(Input, "[RenHDrum] DualSense haptics creation failed for {:04X}:{:04X}",
                  vendor_id, product_id);
        return nullptr;
    }

    // Voice coils only. The speaker level also gates the library's extra layers (heavy-hit layer,
    // speaker taps, triggers), so pinning it to zero keeps the pad to what the game sent.
    if (api.HasSpeakerSetter()) {
        static_cast<void>(api.ds_dsp_set_speaker(dsp, 0));
    }

    auto pad = std::unique_ptr<RenHDrumPad>(new RenHDrumPad());
    pad->dualsense = dsp;

    g_active_pads.fetch_add(1, std::memory_order_relaxed);

    // The endpoint belongs to the attach, not to the emulation thread: the first open runs from the
    // input pump, so no game thread ever waits on WASAPI initialisation.
    LOG_INFO(Input, "[RenHDrum] DualSense voice coils armed on {:04X}:{:04X}", vendor_id, product_id);

    return pad;
}

RenHDrumPad::~RenHDrumPad() {
    Cleanup();

    g_active_pads.fetch_sub(1, std::memory_order_relaxed);
}

bool RenHDrumPad::Push(bool is_right, const Common::Input::VibrationStatus& vibration,
                       std::int64_t now_us) {
    std::scoped_lock lock{mutex};

    // No stream yet means the endpoint has not appeared: the standard rumble keeps this pad while
    // the pump retries the device.
    if (dualsense == nullptr || !IsStreaming()) {
        return false;
    }

    Get().ds_dsp_set_half_target(dualsense, is_right, vibration.low_amplitude,
                                 vibration.low_frequency, vibration.high_amplitude,
                                 vibration.high_frequency);

    last_push_us.store(now_us, std::memory_order_relaxed);

    return true;
}

void RenHDrumPad::Maintain(SDL_Joystick* joystick, std::int64_t now_us) {
    const std::int64_t last_push = last_push_us.load(std::memory_order_relaxed);

    if (last_push != 0 && now_us - last_push >= IdleSilenceUs) {
        Silence();
    }

    bool need_audio = false;
    bool device_lost = false;

    {
        std::scoped_lock lock{mutex};

        if (dualsense == nullptr) {
            return;
        }

        if (!IsStreaming()) {
            need_audio = true;
        } else if (now_us >= next_verify_us) {
            next_verify_us = now_us + AudioVerifyUs;
            device_lost = !AudioEndpointAlive(audio_device, device_name);
        }
    }

    if (need_audio) {
        EnsureAudio(joystick, now_us);
        return;
    }

    if (device_lost) {
        LOG_WARNING(Input, "[RenHDrum] DualSense audio endpoint lost, back to the standard rumble");
        CloseAudio();
    }
}

void RenHDrumPad::Silence() {
    std::scoped_lock lock{mutex};

    // One shot: a fresh Push arms the pad again.
    if (last_push_us.exchange(0, std::memory_order_relaxed) == 0 || dualsense == nullptr) {
        return;
    }

    // The synthesizer ramps its coils down on its own once both targets are zero.
    Get().ds_dsp_set_half_target(dualsense, false, 0.0f, 0.0f, 0.0f, 0.0f);
    Get().ds_dsp_set_half_target(dualsense, true, 0.0f, 0.0f, 0.0f, 0.0f);

    LOG_INFO(Input, "[RenHDrum] no vibration for {} ms, actuators stopped", IdleSilenceUs / 1000);
}

bool RenHDrumPad::EnsureAudio(SDL_Joystick* joystick, std::int64_t now_us) {
    if (joystick == nullptr) {
        return false;
    }

    std::scoped_lock lock{mutex};

    if (dualsense == nullptr) {
        return false;
    }

    if (IsStreaming()) {
        return true;
    }

    if (now_us < next_open_us) {
        return false;
    }

    ++open_attempts;
    next_open_us =
        now_us + (open_attempts <= AudioFastAttempts ? AudioFastRetryUs : AudioSlowRetryUs);

    InitAudioSubsystem();

    const int device_count = SDL_GetNumAudioDevices(0);
    bool opened = false;

    for (int index = 0; index < device_count && !opened; ++index) {
        const char* name = SDL_GetAudioDeviceName(index, 0);

        if (!IsDualSenseEndpoint(name)) {
            continue;
        }

        SDL_AudioSpec desired{};
        desired.freq = AudioSampleRate;
        desired.format = AUDIO_F32;
        desired.channels = static_cast<Uint8>(AudioChannels);
        desired.samples = AudioBufferFrames;
        desired.callback = &RenHDrumPad::AudioCallback;
        desired.userdata = this;

        // No allowed changes: the voice coils only exist on the native 4-channel layout, and SDL
        // must not mix game audio into them.
        SDL_AudioSpec obtained{};
        const SDL_AudioDeviceID device = SDL_OpenAudioDevice(name, 0, &desired, &obtained, 0);

        if (device == 0) {
            continue;
        }

        if (obtained.freq != AudioSampleRate || obtained.channels != AudioChannels ||
            obtained.format != AUDIO_F32 || !ClaimAudioDevice(device)) {
            SDL_CloseAudioDevice(device);
            continue;
        }

        audio_dsp.store(dualsense, std::memory_order_release);
        audio_device = device;
        device_name = name;
        next_verify_us = now_us + AudioVerifyUs;

        SDL_PauseAudioDevice(device, 0);

        // The voice coils take over: the counterweight motors must not cancel them.
        SDL_JoystickRumble(joystick, 0, 0, 0);

        LOG_INFO(Input, "[RenHDrum] DualSense voice coils streaming on \"{}\"", name);

        opened = true;
    }

    return opened;
}

void RenHDrumPad::CloseAudio() {
    std::scoped_lock lock{mutex};

    if (audio_device == 0) {
        return;
    }

    SDL_PauseAudioDevice(audio_device, 1);
    // Waits for the audio callback to return, so the synthesizer can go away next.
    SDL_CloseAudioDevice(audio_device);
    audio_dsp.store(nullptr, std::memory_order_release);
    ReleaseAudioDevice(audio_device);
    audio_device = 0;
    device_name.clear();
}

void RenHDrumPad::FillAudio(Uint8* stream, int len) {
    if (stream == nullptr || len <= 0) {
        return;
    }

    RenHdcDualSenseDsp* dsp = audio_dsp.load(std::memory_order_acquire);

    if (dsp == nullptr) {
        std::memset(stream, 0, static_cast<std::size_t>(len));
        return;
    }

    int frames = len / AudioBytesPerFrame;
    int offset = 0;

    while (frames > 0) {
        const int chunk = frames < AudioChunkFrames ? frames : AudioChunkFrames;
        const auto bytes =
            static_cast<std::size_t>(chunk) * static_cast<std::size_t>(AudioBytesPerFrame);

        if (Get().ds_dsp_fill_f32(dsp, audio_chunk.data(), static_cast<std::size_t>(chunk)) != 0) {
            // Never hand uninitialised memory to the actuators: it would be an audible pop.
            std::memset(audio_chunk.data(), 0, bytes);
        }

        std::memcpy(stream + offset, audio_chunk.data(), bytes);

        offset += static_cast<int>(bytes);
        frames -= chunk;
    }
}

void SDLCALL RenHDrumPad::AudioCallback(void* userdata, Uint8* stream, int len) {
    if (userdata == nullptr) {
        return;
    }

    static_cast<RenHDrumPad*>(userdata)->FillAudio(stream, len);
}

void RenHDrumPad::Cleanup() {
    CloseAudio();

    std::scoped_lock lock{mutex};

    last_push_us.store(0, std::memory_order_relaxed);

    if (dualsense != nullptr) {
        Get().ds_dsp_destroy(dualsense);
        dualsense = nullptr;
    }
}

} // namespace InputCommon::RenHDrum
