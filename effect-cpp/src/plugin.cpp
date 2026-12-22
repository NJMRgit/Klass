#include "KwinVersion.h"
#include "DecorationsEffect.h"

namespace KlassDecorations
{
KWIN_EFFECT_FACTORY_SUPPORTED(Effect, "metadata.json", return klassKwinMatches() && Effect::supported();)
}

#include "plugin.moc"
