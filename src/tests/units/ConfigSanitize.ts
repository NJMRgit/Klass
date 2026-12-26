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
