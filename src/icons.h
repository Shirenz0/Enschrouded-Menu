#pragma once

#include "layer.h"

#include "imgui.h"

#include <cstdint>

// Item icons for the Items tab: PNGs decoded on a worker thread (WIC, scaled to 64x64), uploaded
// to Vulkan images on the render thread and registered with the ImGui Vulkan backend. Only icons
// that are asked for are loaded; old ones are released (LRU, delayed until no frame uses them).
namespace icons {

// Vertex colour to draw icons with. On HDR10 the overlay keeps this colour at full white
// (icon pixels are already PQ-encoded), on SDR it is practically white.
constexpr ImU32 kTint = IM_COL32(254, 254, 254, 255);

// Pool size the ImGui backend needs on top of its own use (one descriptor set per icon).
constexpr uint32_t kMaxTextures = 400;

void setDevice(DeviceData* d, VkQueue queue, uint32_t family);
// Once per frame on the render thread, before the UI is built: uploads decoded icons.
// `hdr10` = the swapchain is HDR10 (icon pixels get the menu's PQ encoding).
void frame(bool hdr10);
// Texture for item `id` (icons::iconDir()/<id>.png), or 0 while it is still loading / missing.
ImTextureID get(uint32_t id);
// Drops all textures (device lost / destroyed). Call with the device idle.
void shutdown();

} // namespace icons
