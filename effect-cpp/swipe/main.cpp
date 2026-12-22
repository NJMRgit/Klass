/*
    Klass touchpad swipe plugin entry. License: GPL-3.0-or-later.
*/
#include "SwipeEffect.h"
#include "KwinVersion.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(SwipeEffect,
                              "metadata.json",
                              return klassKwinMatches();)

} // namespace KWin

#include "main.moc"
