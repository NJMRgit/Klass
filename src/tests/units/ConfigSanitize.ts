tests.register("Config: absurd numbers are clamped, non-numbers fall back to the default", 1, () => {
    Assert.equal(sanitizeConfigNumber("UInt", 99999999999, 16), 100000);
    Assert.equal(sanitizeConfigNumber("UInt", -5, 16), 0);
    Assert.equal(sanitizeConfigNumber("Int", -99999999999, 0), -100000);
    Assert.equal(sanitizeConfigNumber("UInt", "abc", 16), 16);
    Assert.equal(sanitizeConfigNumber("Double", Infinity, 1.5), 1.5);
    Assert.equal(sanitizeConfigNumber("Double", "", 1.5), 1.5);
    Assert.equal(sanitizeConfigNumber("Double", "2.5", 1.5), 2.5);
    Assert.equal(sanitizeConfigNumber("UInt", 40, 16), 40);
    Assert.equal(sanitizeConfigNumber("String", "x", ""), "x");
    Assert.equal(sanitizeConfigNumber("Bool", true, false), true);
});

tests.register("Config: touchscreen gestures are opt-in (niri has none)", 1, () => {
    const def = configDef.find(entry => entry.name === "touchscreenGestures");
    Assert.equal(def !== undefined, true);
    Assert.equal(def!.default, false);
});

tests.register("Config: numeric strings must be trimmed decimals, integers are rounded sensibly", 1, () => {
    // whitespace-only, arrays, booleans and hex/exponent strings are not numbers
    Assert.equal(sanitizeConfigNumber("UInt", "   ", 16), 16);
    Assert.equal(sanitizeConfigNumber("UInt", ["5"], 16), 16);
    Assert.equal(sanitizeConfigNumber("UInt", "", 16), 16);
    Assert.equal(sanitizeConfigNumber("UInt", "0x10", 16), 16);
    Assert.equal(sanitizeConfigNumber("UInt", "1e3", 16), 16);
    Assert.equal(sanitizeConfigNumber("UInt", "Infinity", 16), 16);
    Assert.equal(sanitizeConfigNumber("Double", "1e999", 1.5), 1.5);
    // trimmed decimal strings work, UInt floors, Int rounds, limits apply
    Assert.equal(sanitizeConfigNumber("UInt", " 40 ", 16), 40);
    Assert.equal(sanitizeConfigNumber("UInt", "2.5", 16), 2);
    Assert.equal(sanitizeConfigNumber("UInt", 2.9, 16), 2);
    Assert.equal(sanitizeConfigNumber("Int", "-2.5", 16), -2);
    Assert.equal(sanitizeConfigNumber("Int", "-2.6", 16), -3);
    Assert.equal(sanitizeConfigNumber("Double", " 2.5 ", 1.5), 2.5);
    Assert.equal(sanitizeConfigNumber("UInt", null, 16), 16);
    Assert.equal(sanitizeConfigNumber("String", 123, ""), 123);
});

tests.register("Config: sanitizeConfigValue uses the definition's type", 1, () => {
    Assert.equal(sanitizeConfigValue("gapsInnerHorizontal", -5), 0);
    Assert.equal(sanitizeConfigValue("gapsInnerHorizontal", 999999999), 100000);
    Assert.equal(sanitizeConfigValue("shadowOffsetX", -2.6), -3);
    Assert.equal(sanitizeConfigValue("overviewShadowOffsetY", -4.5), -4.5);
    Assert.equal(sanitizeConfigValue("nonexistent", 5), 5);
});
