// KWin window data roles shared between Klass's effects. License: GPL-3.0-or-later.
#pragma once

namespace KlassRoles
{
// true while the window demands attention; Klass sets it from the script's urgent list, and the bundled
// Rounded Corners effect uses it for the urgent outline colour.
constexpr int UrgentWindow = 0x4B495255;
// true while a popup is in its opening animation: Glass keeps the blurred backing opaque while the popup content
// fades in, so the blur does not pulse with the fading content on bright wallpapers.
constexpr int PopupBlurOpaque = 0x4B495042;
}
