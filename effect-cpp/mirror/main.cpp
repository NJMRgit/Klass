/*
    Klass screencast mirror plugin entry. License: GPL-3.0-or-later.
*/
#include "MirrorEffect.h"
#include "KwinVersion.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(MirrorEffect,
                              "metadata.json",
                              return klassKwinMatches();)

} // namespace KWin

#include "main.moc"
