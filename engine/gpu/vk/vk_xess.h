// (HeyListen, Claude 15/12) Intel XeSS-SR as an engine of the temporal upscaler (vk_temporal.h; vk_xess.cpp). Intel's
// libxess.dll is loaded at run time from RX_VK_XESS_DIR, the executable's folder or the game folder; none ships with
// Hookshot. Only the SDK's MIT headers are built in (third_party/xess). Where the library loads, XeSS is a choice of the
// Upscaler row of its own (upscaler_rows.h XESS, Native AA at the Render resolution's native choice); RX_VK_XESS=0 takes it
// away, RX_VK_XESS_FORCE=1 / 2 puts it over the row for a run (vk_temporal.cpp).
#pragma once
#include <vector>

#include "vk_internal.h"

namespace mkwvk {

struct TemporalEngine;

/// XeSS not turned off for this run (RX_VK_XESS=0)
bool xess_requested();
/// XeSS can run on this device: asked for, Intel's library loaded and the device made with what it needs
bool xess_active();
/// What XeSS needs of the device: its extensions into want (when the device has them all), before vkCreateDevice
void xess_device_extensions(std::vector<const char*>& want, const std::vector<VkExtensionProperties>& all);
/// Its features patched into the device's feature chain (next: VkDeviceCreateInfo::pNext); returns the chain to use
const void* xess_device_features(const void* next);
/// XeSS as the temporal upscaler's engine
const TemporalEngine* xess_engine();

}  // namespace mkwvk
