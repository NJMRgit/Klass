// Test of effect-cpp/common/KwinVersion.h: the effects load only into the KWin they were built for (issue 153).
// Build and run: tools/test-kwin-version.sh
#define KLASS_KWIN_BUILT "6.6.7"
#include "KwinVersion.h"

#include <cstdio>

static int failures = 0;
static void check(bool got, bool want, const char *what)
{
    if (got != want) {
        std::printf("FAIL %s\n", what);
        ++failures;
    } else {
        std::printf("ok   %s\n", what);
    }
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    check(klassVersionMatches("6.6.7", "6.6.7"), true, "same version loads");
    check(klassVersionMatches("6.6.7\n", " 6.6.7"), true, "whitespace is ignored");
    check(klassVersionMatches("6.6.8", "6.6.7"), false, "bugfix release refuses");
    check(klassVersionMatches("6.7.0", "6.6.7"), false, "minor release refuses");
    check(klassVersionMatches("6.6.70", "6.6.7"), false, "prefix is not a match");
    check(klassVersionMatches("6.6.7.1", "6.6.7"), false, "four-part version refuses");
    check(klassVersionMatches("", "6.6.7"), true, "unknown running version is not checked");

    // the real entry point: reads the application version once
    QCoreApplication::setApplicationVersion("6.6.7");
    check(klassKwinMatches(), true, "klassKwinMatches with the built version");
    QCoreApplication::setApplicationVersion("6.8.0");
    check(klassKwinMatches(), true, "the answer is cached for the process");
    return failures ? 1 : 0;
}
