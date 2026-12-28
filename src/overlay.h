#pragma once

#include "layer.h"

namespace overlay {

void onSwapchainCreated(DeviceData* d, VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& ci);
void onSwapchainDestroyed(DeviceData* d, VkSwapchainKHR swapchain);
void onDeviceDestroyed(DeviceData* d);

// Draws the overlay into the image about to be presented. Returns true when it submitted work;
// the caller must then present waiting on *doneSemaphore instead of the app's semaphores.
bool onPresent(DeviceData* d, VkQueue queue, uint32_t queueFamily, const VkPresentInfoKHR* info,
               VkSemaphore* doneSemaphore);

// Menu paper white on HDR10 swapchains. 0 = automatic (Windows SDR white level of the game's
// monitor, 200 nits when that cannot be read).
void setPaperWhiteOverride(float nits);

// The menu's HDR10 encoding for one RGBA8 pixel (sRGB in, PQ BT.2020 at paper white out).
uint32_t encodeHdr10Pixel(uint32_t rgba);

} // namespace overlay
