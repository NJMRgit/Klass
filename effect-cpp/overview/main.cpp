/*
    Klass overview plugin entry. License: GPL-3.0-or-later.
*/
#include "OverviewEffect.h"
#include "KwinVersion.h"

namespace KWin
{

KWIN_EFFECT_FACTORY_SUPPORTED(OverviewEffect,
                              "metadata.json",
                              return klassKwinMatches();)

} // namespace KWin

#include "main.moc"
