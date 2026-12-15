// (HeyListen, Claude 15/12) Intel XeSS-SR as an engine of the temporal upscaler (vk_temporal.h; vk_xess.cpp). Intel's
// libxess.dll is loaded at run time from RX_VK_XESS_DIR, the executable's folder or the game folder; none ships with
// Hookshot. Only the SDK's MIT headers are built in (third_party/xess). RX_VK_XESS=1 asks for it: it then takes FSR 4's slot
// of the chain (the Upscaler row's FSR 4, or RX_VK_FSR4=1 implied), and FSR 4's library is not needed.
#pragma once
#include <vector>

#include "vk_internal.h"

namespace mkwvk {

struct TemporalEngine;

/// RX_VK_XESS=1 set for this run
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
