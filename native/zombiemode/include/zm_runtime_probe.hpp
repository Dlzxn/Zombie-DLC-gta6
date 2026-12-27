#pragma once

#include <cstdint>

namespace zm {

inline constexpr const char* kModName = "ZombieMode";
inline constexpr const char* kModVersion = "0.0.2-probe";
inline constexpr const char* kTargetGameVersion = "1.0.2.1";
inline constexpr const char* kTargetVodkaVersion = "0.9.1";

void start_runtime_probe_async();
void stop_runtime_probe();

} // namespace zm

extern "C" {
__declspec(dllexport) const char* __cdecl ZM_GetBuildInfo();
__declspec(dllexport) int __cdecl ZM_GetFailClosedStatus();
}
