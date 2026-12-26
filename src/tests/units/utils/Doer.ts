tests.register("Doer: a throwing job does not leave it busy", 1, () => {
    const doer = new Doer();
    let thrown = false;
    try {
        doer.do(() => { throw new Error("kwin said no"); });
    } catch (error) {
        thrown = true;
    }
    Assert.assert(thrown, { message: "the error still comes out" });
    Assert.assert(!doer.isDoing(), { message: "not stuck in doing" });
    doer.do(() => Assert.assert(doer.isDoing()));
    Assert.assert(!doer.isDoing());
});
