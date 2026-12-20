#pragma once
// Dear ImGui D3D12 overlay replacing the CMFM in-game menu.
// Renders on the swapchain back buffer before Present, subclasses WndProc for
// hotkey toggle + mouse/keyboard capture + Reflex latency ping forwarding, and
// controls DLSS, Frame Generation, Reflex, and Sharpness live.
#include "../reflex/presentation.hpp"

namespace mhw::overlay {

// Returns the OverlayListener callbacks to register on Presentation.
mhw::reflex::OverlayListener listener() noexcept;

// True while the overlay panel is currently visible.
bool visible() noexcept;

} // namespace mhw::overlay
