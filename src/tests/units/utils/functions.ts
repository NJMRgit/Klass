tests.register("prototype helpers are non-enumerable and still work", 1, () => {
    Assert.equal((2.6).round(), 3);
    Assert.equal((2.9).floor(), 2);
    Assert.equal((2.1).ceil(), 3);
    const keys: string[] = [];
    const numberValue: any = 5;
    for (const key in numberValue) {
        keys.push(key);
    }
    Assert.equal(keys.length, 0, { message: "for-in saw: " + keys.join(",") });
    Assert.equal(Object.keys(Number.prototype).includes("round"), false);
    Assert.equal(Object.prototype.propertyIsEnumerable.call(Number.prototype, "round"), false);
    Assert.equal(Object.prototype.propertyIsEnumerable.call(Function.prototype, "partial"), false);
    const add = ((a: number, b: number) => a + b).partial(2);
    Assert.equal(add(3), 5);
});
