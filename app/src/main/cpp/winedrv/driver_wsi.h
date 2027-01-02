#pragma once
// Vulkan presentation for winevexa.drv: frames go to the app over a pixel stream instead of through the
// X server. Everything about other surfaces, and every other name, is passed on to
// Vexa_X11VulkanGetProcAddr, so this takes its place in the loader.
extern "C" void *Vexa_DriverVulkanGetProcAddr(const char *name);
