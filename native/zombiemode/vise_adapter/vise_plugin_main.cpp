#include "vise_abi_v1.h"
#include "zm_vise_adapter.hpp"

#include <memory>

namespace {
std::unique_ptr<zm::ViseGameAdapter> g_adapter;
constexpr const char kPluginName[] = "ZombieMode";
constexpr const char kPluginVersion[] = "0.0.2-vise";
constexpr const char kPluginAuthor[] = "Zombie-DLC-gta6";
} // namespace

VISE_PLUGIN_START_EARLY(const vise_target_image_info_v1* image) {
    zm::ViseGameAdapter::record_early_image(image);
}

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info) {
        return VISE_ERR_INVALID_ARG;
    }
    if (host->abi_major != VISE_ABI_MAJOR || host->abi_minor < VISE_ABI_MINOR) {
        return VISE_ERR_ABI_MISMATCH;
    }

    info->size = sizeof(*info);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = VISE_ABI_MINOR;
    info->name = {kPluginName, sizeof(kPluginName) - 1};
    info->version = {kPluginVersion, sizeof(kPluginVersion) - 1};
    info->author = {kPluginAuthor, sizeof(kPluginAuthor) - 1};

    g_adapter = std::make_unique<zm::ViseGameAdapter>(host);
    if (!g_adapter->initialize()) {
        g_adapter.reset();
        return VISE_ERR_INTERNAL;
    }
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* /*host*/) {
    if (g_adapter) {
        g_adapter->shutdown();
        g_adapter.reset();
    }
}

extern "C" {

__declspec(dllexport) const char* __cdecl ZM_GetBuildInfo() {
    return "ZombieMode v0.0.2-vise (VISE ABI 1.6+ plugin / GTA VI 1.0.2.1 / VODKA 0.9.1)";
}

__declspec(dllexport) int __cdecl ZM_GetViseAdapterAbi() {
    return (VISE_ABI_MAJOR * 100) + VISE_ABI_MINOR;
}

}
