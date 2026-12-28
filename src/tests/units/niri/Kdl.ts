tests.register("Kdl: malformed input throws instead of silently truncating", 1, () => {
    const malformed = ["}", "a }", "{", "a { b", "/*", "/* /* */", "\"unterminated", "r#\"raw", "(u8", "a \\", "= =", "a ="];
    for (const text of malformed) {
        let threw = false;
        try {
            Kdl.parse(text);
        } catch (error) {
            threw = true;
        }
        Assert.equal(threw, true, { message: "expected Kdl.parse to throw for " + JSON.stringify(text) });
    }

    // deep nesting is rejected before the JS stack overflows
    let deepError: any = null;
    try {
        Kdl.parse("a { ".repeat(500) + "}".repeat(500));
    } catch (error) {
        deepError = error;
    }
    Assert.assert(deepError !== null, { message: "deep nesting should throw" });
    Assert.assert(!(deepError instanceof RangeError), { message: "deep nesting should not overflow the stack: " + deepError });
    const shallow = Kdl.parse("a { b { c 1 } }");
    Assert.equal(shallow[0].children[0].children[0].args[0], "1");
});

tests.register("Kdl: __proto__ and constructor property names are kept as data", 1, () => {
    const node = Kdl.parse('a __proto__=1 constructor=2')[0];
    Assert.equal(Object.getPrototypeOf(node.props), null);
    Assert.equal(Object.prototype.hasOwnProperty.call(node.props, "__proto__"), true);
    Assert.equal(node.props["__proto__"], "1");
    Assert.equal(node.props["constructor"], "2");
    Assert.equal(({} as any).constructor, Object);
});
