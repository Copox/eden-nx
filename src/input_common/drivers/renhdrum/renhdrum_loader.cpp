// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "common/dynamic_library.h"
#include "common/fs/path_util.h"
#include "common/logging.h"
#include "input_common/drivers/renhdrum/renhdrum_loader.h"

namespace InputCommon::RenHDrum {
namespace {

std::once_flag g_load_once;
Common::DynamicLibrary g_library;
Api g_api;
std::string g_library_path;

[[nodiscard]] std::vector<std::string> CandidateNames() {
#if defined(_WIN32)
    return {"renhdrum.dll"};
#elif defined(__APPLE__)
    return {"librenhdrum.dylib", "renhdrum.dylib"};
#else
    return {"librenhdrum.so", "renhdrum.so"};
#endif
}

// Tries the plain library name first (let the loader use its search paths), then the copy that sits
// next to the executable, which is where users are told to put it.
[[nodiscard]] bool OpenLibrary() {
    const std::filesystem::path exe_dir = Common::FS::GetExeDirectory();

    for (const std::string& name : CandidateNames()) {
        if (g_library.Open(name.c_str())) {
            g_library_path = name;
            return true;
        }

        const std::string beside_exe = (exe_dir / name).string();

        if (g_library.Open(beside_exe.c_str())) {
            g_library_path = beside_exe;
            return true;
        }
    }

    return false;
}

template <typename T>
[[nodiscard]] bool Resolve(const char* name, T& out) {
    void* symbol = g_library.GetSymbolAddress(name);

    if (symbol == nullptr) {
        return false;
    }

    out = reinterpret_cast<T>(symbol);

    return true;
}

// Only reached when HD rumble is enabled, so every problem here is worth a warning: otherwise the
// feature silently falls back to the standard rumble with nothing in the log.
void Load() {
    if (!OpenLibrary()) {
        LOG_WARNING(Input,
                    "[RenHDrum] renhdrum.dll not found next to the executable, HD rumble stays off");
        return;
    }

    LOG_INFO(Input, "[RenHDrum] loaded {}", g_library_path);

    Api api;

    const bool required_found =
        Resolve("renhdrum_version", api.version) &&
        Resolve("renhdrum_dualsense_dsp_create", api.ds_dsp_create) &&
        Resolve("renhdrum_dualsense_dsp_destroy", api.ds_dsp_destroy) &&
        Resolve("renhdrum_dualsense_dsp_set_half_target", api.ds_dsp_set_half_target) &&
        Resolve("renhdrum_dualsense_dsp_fill_f32", api.ds_dsp_fill_f32);

    if (!required_found) {
        LOG_WARNING(Input, "[RenHDrum] {} lacks the required entry points, HD rumble stays off",
                    g_library_path);
        g_library.Close();
        return;
    }

    const std::uint32_t version = api.version();
    const std::uint32_t header_major = ValidatedVersion >> 16;

    if (version < MinimumVersion || (version >> 16) != header_major) {
        LOG_WARNING(Input,
                    "[RenHDrum] {} is version {:#08x}, but 0.9.0 or newer is required; HD rumble "
                    "stays off",
                    g_library_path, version);
        g_library.Close();
        return;
    }

    // Optional symbols: a missing one only disables that safety call.
    static_cast<void>(Resolve("renhdrum_dualsense_dsp_set_speaker", api.ds_dsp_set_speaker));

    g_api = api;

    if (version > ValidatedVersion) {
        LOG_WARNING(Input,
                    "[RenHDrum] {} is version {:#08x}, newer than the validated {:#08x}; HD rumble "
                    "may behave differently",
                    g_library_path, version, ValidatedVersion);
    }

    LOG_INFO(Input, "[RenHDrum] HD rumble engine ready (version {:#08x})", version);
}

} // Anonymous namespace

const Api& Get() {
    std::call_once(g_load_once, Load);

    return g_api;
}

bool IsAvailable() {
    std::call_once(g_load_once, Load);

    return g_api.version != nullptr;
}

std::uint32_t Version() {
    const Api& api = Get();

    return api.version != nullptr ? api.version() : 0;
}

} // namespace InputCommon::RenHDrum
