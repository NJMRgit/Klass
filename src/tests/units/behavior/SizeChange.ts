tests.register("SizeChange: finite ranges and malformed numbers", 1, () => {
    const ok = SizeChange.parse("+10%")!;
    Assert.equal(ok.percent, true);
    Assert.equal(ok.relative, true);
    Assert.equal(ok.value, 10);
    Assert.equal(SizeChange.parse("-100px")!.value, -100);
    Assert.equal(SizeChange.parse("50")!.percent, false);

    for (const bad of ["Infinity", "-Infinity", "NaN", "1e999", "1e999%", "999999999999%", "1000000000000px", "10.5", ""]) {
        Assert.equal(SizeChange.parse(bad), undefined, { message: bad });
    }
    const list = SizeChange.parseList("50%, Infinity, 1e999, 25%");
    Assert.equal(list.length, 4);
    Assert.equal(list[1], undefined);
    Assert.equal(list[0]!.value, 50);
    Assert.equal(list[3]!.value, 25);
});
