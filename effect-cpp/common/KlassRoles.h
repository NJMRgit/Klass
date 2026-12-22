// KWin window data roles shared between Klass's effects. License: GPL-3.0-or-later.
#pragma once

namespace KlassRoles
{
// true while the window demands attention; Klass sets it from the script's urgent list, and the bundled
// Rounded Corners effect uses it for the urgent outline colour.
constexpr int UrgentWindow = 0x4B495255;
}
