// X11 and Wine clients that report odd sizes and hints must still end up tiled at a sane size

function checkSane(label: string, clients: MockKwinClient[]) {
    for (const c of clients) {
        const f = c.frameGeometry;
        const ok = [f.x, f.y, f.width, f.height].every(v => isFinite(v)) && f.width >= 0.75 && f.height >= 0.75; // the mock jitters frames by up to 0.25
        Assert.assert(ok, { message: `${label}: frame ${f.x},${f.y} ${f.width}x${f.height}` });
    }
}

const oddOnes: { name: string, make: () => MockKwinClient }[] = [
    { name: "0x0", make: () => new MockKwinClient(new MockQmlRect(0, 0, 0, 0)) },
    { name: "1x1", make: () => new MockKwinClient(new MockQmlRect(0, 0, 1, 1)) },
    { name: "far off-screen", make: () => new MockKwinClient(new MockQmlRect(-9000, -9000, 300, 300)) },
    { name: "min above max", make: () => { const c = new MockKwinClient(new MockQmlRect(0, 0, 300, 300)); c.minSize = new MockQmlSize(500, 400); c.maxSize = new MockQmlSize(300, 200); return c; } },
    { name: "max zero", make: () => { const c = new MockKwinClient(new MockQmlRect(0, 0, 300, 300)); c.maxSize = new MockQmlSize(0, 0); return c; } },
    { name: "max negative", make: () => { const c = new MockKwinClient(new MockQmlRect(0, 0, 300, 300)); c.maxSize = new MockQmlSize(-1, -1); return c; } },
    { name: "min bigger than screen", make: () => { const c = new MockKwinClient(new MockQmlRect(0, 0, 300, 300)); c.minSize = new MockQmlSize(5000, 5000); return c; } },
    { name: "fixed width only", make: () => { const c = new MockKwinClient(new MockQmlRect(0, 0, 300, 300)); c.minSize = new MockQmlSize(300, 100); c.maxSize = new MockQmlSize(300, 9999); return c; } },
    { name: "huge frame", make: () => new MockKwinClient(new MockQmlRect(0, 0, 20000, 20000)) },
];

for (const odd of oddOnes) {
    tests.register(`X11 hard: ${odd.name} client among normal ones`, 1, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config);
        const [a, b] = workspaceMock.createClientsWithWidths(300, 300);
        const weird = odd.make();
        weird.caption = "weird";
        workspaceMock.createWindows(weird);
        const c = workspaceMock.createClientsWithWidths(300)[0];
        checkSane("after open", [a, b, weird, c]);
        for (const shortcut of ["focus-left", "focus-left", "window-toggle-floating", "window-toggle-floating", "column-width-increase", "column-width-maximize", "window-move-left", "focus-right"]) {
            workspaceMock.activeWindow = weird;
            qtMock.fireShortcut(shortcut);
            checkSane(shortcut, [a, b, weird, c]);
        }
    });
}
