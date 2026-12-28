tests.register("collections and math edge cases", 1, () => {
    // uniq keeps a leading undefined (only consecutive duplicates are removed)
    Assert.equalArrays(uniq([undefined, undefined, 1, 1, undefined, undefined]), [undefined, 1, undefined]);
    Assert.equalArrays(uniq([2, 1, 2]), [2, 1, 2]);
    Assert.equalArrays(uniq([]), []);

    const map = new Map<string, number | undefined>();
    map.set("present", undefined);
    Assert.equal(mapGetOrInit(map, "present", 5), undefined);
    Assert.equal(map.get("present"), undefined);
    Assert.equal(map.has("present"), true);
    Assert.equal(mapGetOrInit(map, "absent", 5), 5);
    Assert.equal(map.get("absent"), 5);

    // sum of no values is 0, not a TypeError
    Assert.equal(sum(), 0);
    Assert.equal(sum(1, 2, 3), 6);
    Assert.equal(sum(...[]), 0);
    Assert.equal(clamp(NaN, 10, 20), 10);
    Assert.equal(clamp(Infinity, 10, 20), 20);
    Assert.equal(clamp(-Infinity, 10, 20), 10);
});
