#include "KwinVersion.h"
#include "MotionEffect.h"

namespace KlassMotion
{
KWIN_EFFECT_FACTORY_SUPPORTED(Effect, "metadata.json", return klassKwinMatches() && Effect::supported();)
}

#include "plugin.moc"
