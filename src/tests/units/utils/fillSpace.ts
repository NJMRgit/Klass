tests.register("fillSpace", 1, () => {
    const testCases: {
        availableSpace: number,
        items: { min: number, max: number }[],
        expected: number[],
    }[] = [
        {
            availableSpace: 600,
            items: [],
            expected: [],
        },
        {
            availableSpace: 600,
            items: [
                { min: 10, max: 600 },
                { min: 10, max: 600 },
            ],
            expected: [300, 300],
        },
        {
            availableSpace: 700,
            items: [
                { min: 300, max: 300 },
                { min: 300, max: 300 },
            ],
            expected: [300, 300],
        },
        {
            availableSpace: 700,
            items: [
                { min: 300, max: 300 },
                { min: 300, max: 300 },
                { min: 10,  max: 900 },
            ],
            expected: [300, 300, 100],
        },
        {
            availableSpace: 600,
            items: [
                { min: 10, max: 250 },
                { min: 10, max: 500 },
            ],
            expected: [250, 350],
        },
        {
            availableSpace: 600,
            items: [
                { min: 10, max: 250 },
                { min: 400, max: 500 },
            ],
            expected: [200, 400],
        },
        {
            availableSpace: 765,
            items: [
                { min: 10, max: 250 },
                { min: 10, max: 254 },
                { min: 10, max: 500 },
            ],
            expected: [250, 254, 261],
        },
        {
            availableSpace: 600,
            items: [
                { min: 10, max: 150 },
                { min: 400, max: 500 },
            ],
            expected: [150, 450],
        },
        {
            availableSpace: 750,
            items: [
                { min: 10, max: 250 },
                { min: 10, max: 250 },
                { min: 400, max: 500 },
                { min: 10, max: 300 },
            ],
            expected: [117, 117, 400, 116],
        },
        {
            availableSpace: 750,
            items: [
                { min: 10, max: 250 },
                { min: 120, max: 250 },
                { min: 400, max: 500 },
                { min: 10, max: 300 },
            ],
            expected: [115, 120, 400, 115],
        },
        {
            availableSpace: 1200,
            items: [
                { min: 10, max: 250 },
                { min: 10, max: 500 },
            ],
            expected: [250, 500],
        },
        {
            availableSpace: 5,
            items: [
                { min: 10, max: 250 },
                { min: 10, max: 500 },
            ],
            expected: [10, 10],
        },
        {
            availableSpace: 800,
            items: [
                { min: 114, max: 800 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 109, max: 800 },
                { min: 10, max: 800 },
            ],
            expected: [114, 93, 93, 93, 93, 93, 111, 110],
        },
        {
            availableSpace: 801,
            items: [
                { min: 114, max: 800 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 109, max: 800 },
                { min: 10, max: 800 },
            ],
            expected: [114, 93, 93, 93, 93, 93, 111, 111],
        },
        {
            availableSpace: 801,
            items: [
                { min: 114, max: 800 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 109, max: 800 },
                { min: 10, max: 95 },
            ],
            expected: [121, 93, 93, 93, 93, 93, 120, 95],
        },
        {
            availableSpace: 799,
            items: [
                { min: 10, max: 86 },
                { min: 107, max: 800 },
                { min: 107, max: 800 },
                { min: 107, max: 800 },
                { min: 107, max: 800 },
                { min: 107, max: 800 },
                { min: 10, max: 91},
                { min: 105, max: 800 },
            ],
            expected: [80, 107, 107, 107, 107, 107, 79, 105],
        },
        {
            availableSpace: 1029,
            items: [
                { min: 114, max: 800 },
                { min: 114, max: 800 },
                { min: 114, max: 800 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 10, max: 93 },
                { min: 109, max: 800 },
                { min: 10, max: 800 },
            ],
            expected: [114, 114, 114, 93, 93, 93, 93, 93, 111, 111],
        },
        {
            availableSpace: 602,
            items: [
                { min: 10, max: 600 },
                { min: 10, max: 600 },
                { min: 10, max: 600 },
            ],
            expected: [200, 200, 200],
        },
        {
            availableSpace: 602,
            items: [
                { min: 204, max: 600 },
                { min: 202, max: 600 },
                { min: 10, max: 600 },
            ],
            expected: [204, 202, 196],
        },
        {
            availableSpace: 803,
            items: [
                { min: 204, max: 600 },
                { min: 10, max: 600 },
                { min: 10, max: 600 },
                { min: 10, max: 600 },
            ],
            expected: [204, 200, 200, 199],
        },
        {
            availableSpace: 900,
            items: [
                { min: 10, max: 120 },
                { min: 10, max: 250 },
                { min: 500, max: 500 },
                { min: 300, max: 500 },
            ],
            expected: [50, 50, 500, 300],
        },
        {
            availableSpace: 845,
            items: [
                { min: 5, max: 5 },
                { min: 10, max: 40 },
                { min: 500, max: 500 },
                { min: 300, max: 500 },
            ],
            expected: [5, 40, 500, 300],
        },
        {
            availableSpace: 800,
            items: [
                { min: 10, max: 20 },
                { min: 220, max: 221 },
                { min: 250, max: 260 },
                { min: 300, max: 305 },
            ],
            expected: [20, 221, 259, 300],
        },
        // fixed items and exact fits never divide by a zero range (no NaN widths)
        {
            availableSpace: 600,
            items: [
                { min: 300, max: 300 },
                { min: 300, max: 300 },
            ],
            expected: [300, 300],
        },
        {
            availableSpace: 500,
            items: [
                { min: 300, max: 300 },
                { min: 300, max: 300 },
            ],
            expected: [300, 300],
        },
        {
            availableSpace: 700,
            items: [
                { min: 300, max: 300 },
                { min: 300, max: 300 },
            ],
            expected: [300, 300],
        },
        {
            availableSpace: 815,
            items: [
                { min: 5, max: 5 },
                { min: 10, max: 40 },
                { min: 500, max: 500 },
                { min: 300, max: 500 },
            ],
            expected: [5, 10, 500, 300],
        },
        {
            availableSpace: 845,
            items: [
                { min: 5, max: 5 },
                { min: 10, max: 40 },
                { min: 500, max: 500 },
                { min: 300, max: 500 },
            ],
            expected: [5, 40, 500, 300],
        },
    ];

    for (const testCase of testCases) {
        const result = fillSpace(testCase.availableSpace, testCase.items);
        Assert.equalArrays(
            result,
            testCase.expected,
            { message: JSON.stringify(testCase) },
        );
        Assert.assert(result.every(width => Number.isFinite(width)), { message: "non-finite width: " + JSON.stringify(testCase) });
    }
});

tests.register("fitProportional", 1, () => {
    const sum = (a: number[]) => a.reduce((x, y) => x + y, 0);
    const keep = fitProportional(900, [{ width: 100, min: 50, max: 2000 }, { width: 200, min: 50, max: 2000 }]);
    Assert.equalArrays(keep, [300, 600]);
    const clamped = fitProportional(900, [{ width: 100, min: 50, max: 200 }, { width: 200, min: 50, max: 2000 }]);
    Assert.equalArrays(clamped, [200, 700]);
    const thirds = fitProportional(1000, [{ width: 1, min: 1, max: 999 }, { width: 1, min: 1, max: 999 }, { width: 1, min: 1, max: 999 }]);
    Assert.equal(sum(thirds), 1000);
    // two min limits only fit together once the big one is pinned: ratios 1:1:1 on 300, mins 200/10/10
    const order = fitProportional(300, [{ width: 1, min: 200, max: 2000 }, { width: 1, min: 10, max: 2000 }, { width: 1, min: 10, max: 2000 }]);
    Assert.equalArrays(order, [200, 50, 50]);
    // a max that frees space for the others
    Assert.equalArrays(fitProportional(900, [{ width: 1, min: 1, max: 100 }, { width: 1, min: 1, max: 2000 }, { width: 1, min: 1, max: 2000 }]), [100, 400, 400]);
    // mins bigger than the space: everyone gets their min
    Assert.equalArrays(fitProportional(100, [{ width: 1, min: 80, max: 500 }, { width: 1, min: 80, max: 500 }]), [80, 80]);
    Assert.equalArrays(fitProportional(777, [{ width: 5, min: 1, max: 5000 }]), [777]);
    Assert.equalArrays(fitProportional(500, []), []);
});
