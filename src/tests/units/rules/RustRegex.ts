tests.register("RustRegex: niri's patterns mean the same here", 1, () => {
    const matches = (pattern: string, text: string) => RustRegex.compile(pattern).test(text);

    // a search, not a whole-string match
    Assert.equal(matches("firefox$", "org.mozilla.firefox"), true);
    Assert.equal(matches("firefox$", "firefox-esr"), false);
    Assert.equal(matches("^Picture-in-Picture$", "Picture-in-Picture"), true);
    Assert.equal(matches("Mozilla", "Mozilla Firefox"), true);
    Assert.equal(matches(String.raw`^org\.wezfurlong\.wezterm$`, "org.wezfurlong.wezterm"), true);
    Assert.equal(matches(String.raw`^org\.wezfurlong\.wezterm$`, "org-wezfurlong-wezterm"), false);

    // inline flags, \A and \z
    Assert.equal(matches("(?i)alacritty", "Alacritty"), true);
    Assert.equal(matches("(?m)^bar$", "foo\nbar"), true);
    Assert.equal(matches(String.raw`\Afoo\z`, "foo"), true);
    Assert.equal(matches(String.raw`\Afoo\z`, "foo bar"), false);
    Assert.equal(matches("(?x) fo o  # a comment", "foo"), true);

    // groups, classes, escapes
    Assert.equal(matches("(?P<name>ab)+c", "ababc"), true);
    Assert.equal(matches("(?<name>ab)c", "abc"), true);
    Assert.equal(matches("^[[:alpha:]]+$", "Hello"), true);
    Assert.equal(matches("^[[:alpha:]]+$", "Hello1"), false);
    Assert.equal(matches("^[[:digit:][:upper:]]+$", "A1B2"), true);
    Assert.equal(matches(String.raw`\x{41}\x42`, "AB"), true);
    Assert.equal(matches(String.raw`a\-b\ c\#d`, "a-b c#d"), true);
    Assert.equal(matches(String.raw`^\pL+$`, "Привет"), true);
    Assert.equal(matches(String.raw`^\p{Greek}+$`, "αβγ"), true);
    Assert.equal(matches(String.raw`^\PL+$`, "123"), true);
    Assert.equal(matches("[]a]", "]"), true);
    Assert.equal(matches(String.raw`^.$`, "ü"), true);
    Assert.equal(matches("a{2,3}", "caab"), true);

    // what JavaScript cannot say is an error, so that the rule is dropped instead of matching wrongly
    // (including scoped flags and off flags, which would otherwise apply or be ignored globally)
    for (const broken of [
        "[a&&b]", String.raw`\q`, "(unclosed", "[a-z", String.raw`\b{start}`,
        "(?i:alacritty)", "(?-i)foo", "(?i-s)foo", "a(?i)b", "(?U)foo", "(?R)foo",
    ]) {
        let failed = false;
        try {
            RustRegex.compile(broken);
        } catch (error: any) {
            failed = true;
        }
        Assert.equal(failed, true, { message: "pattern " + broken });
    }
});

tests.register("RustRegex: pathological backtracking and oversized inputs are rejected", 1, () => {
    const rejected = [
        "(a+)+$", "(a*)*", "(a?)+", "(a{1,})+", "(?:a+)+", "((a+))+", "(a|aa)+", "(a|a)+",
        "x(a+)+b", "(.*a){20}",
    ];
    for (const pattern of rejected) {
        let failed = false;
        try {
            RustRegex.compile(pattern);
        } catch (error: any) {
            failed = true;
        }
        Assert.equal(failed, true, { message: "unsafe pattern " + pattern });
    }
    // normal nested groups, quantified classes and top-level alternations still work
    Assert.equal(RustRegex.compile("((a)(b))c").test("abc"), true);
    Assert.equal(RustRegex.compile("^([a-z]+)$").test("abc"), true);
    Assert.equal(RustRegex.compile("foo|bar").test("bar"), true);
    Assert.equal(RustRegex.compile("^a{2,4}$").test("aaa"), true);
    let tooLong = false;
    try {
        RustRegex.compile("a".repeat(RustRegex.MAX_PATTERN_LENGTH + 1));
    } catch (error: any) {
        tooLong = true;
    }
    Assert.equal(tooLong, true);
    let nonString = false;
    try {
        RustRegex.compile(123 as any);
    } catch (error: any) {
        nonString = true;
    }
    Assert.equal(nonString, true);
    Assert.equal(RustRegex.isSafeText("a".repeat(RustRegex.MAX_TEXT_LENGTH)), true);
    Assert.equal(RustRegex.isSafeText("a".repeat(RustRegex.MAX_TEXT_LENGTH + 1)), false);
});
