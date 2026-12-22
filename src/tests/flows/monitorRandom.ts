// random output layouts (sizes, offsets, stacked, negative coordinates), hotplug and moves between outputs
{
    function lcg(seed: number) {
        let a = seed >>> 0;
        return () => {
            a = (a + 0x6D2B79F5) >>> 0;
            let t = a;
            t = Math.imul(t ^ (t >>> 15), t | 1);
            t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
            return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
        };
    }

    function randomLayout(rnd: () => number, count: number): [string, MockQmlRect][] {
        const sizes = [[1920, 1080], [1536, 864], [1280, 720], [1080, 1920], [2560, 1440], [1600, 900]];
        const result: [string, MockQmlRect][] = [];
        let x = Math.round(rnd() * 3) * 100 - 200;
        let y = 0;
        const mode = Math.floor(rnd() * 4);
        for (let i = 0; i < count; i++) {
            const [w, h] = sizes[Math.floor(rnd() * sizes.length)];
            if (mode === 0 || i === 0) {
                result.push(["DP-" + (i + 1), new MockQmlRect(x, y, w, h)]);
                x += w;
                y = Math.round(rnd() * 3) * 60 - 60;
            } else if (mode === 1) {
                result.push(["DP-" + (i + 1), new MockQmlRect(x - w, y, w, h)]); // to the left of the previous one
                x -= w;
            } else if (mode === 2) {
                const prev = result[i - 1][1];
                result.push(["DP-" + (i + 1), new MockQmlRect(prev.x, rectBottom(prev), w, h)]); // stacked
            } else {
                const prev = result[i - 1][1];
                result.push(["DP-" + (i + 1), new MockQmlRect(prev.x, prev.y - h, w, h)]); // above
            }
        }
        return result;
    }

    function check(workspaceMock: MockWorkspace, world: World, label: string) {
        const rects = Array.from(workspaceMock.outputRects.values());
        const unionBottom = Math.max(...rects.map(r => rectBottom(r)));
        const fail = (message: string): never => { throw new Error(label + ": " + message); };
        world.do((cm, dm) => {
            const names = new Set(workspaceMock.screens.map(s => s.name));
            for (const [key, desktop] of dm.getKeyedDesktops()) {
                if (!names.has(desktop.outputName) && desktop.grid.getColumns().length > 0) {
                    fail("columns on the grid of the missing output " + key);
                }
            }
            for (const [key, desktop] of dm.getKeyedDesktops()) {
                const rect = workspaceMock.outputRects.get(desktop.outputName);
                const output = workspaceMock.screens.find(s => s.name === desktop.outputName);
                if (rect === undefined || output === undefined || desktop.kwinDesktop !== workspaceMock.currentDesktopForScreen(output)) {
                    continue;
                }
                for (const column of desktop.grid.getColumns()) {
                    for (const window of column.getWindows()) {
                        const client = window.client.kwinClient as MockKwinClient;
                        const special = client.fullScreen || client.maximizedHorizontally || client.maximizedVertically;
                        const frame = client.getActualFrameGeometry();
                        if (special && process.env.HUNT_SPECIAL !== undefined && frame.y < unionBottom - 1 && (frame.y < rect.y - 1 || rectBottom(frame) > rectBottom(rect) + 1)) {
                            fail(`${client.caption} (full-screen ${client.fullScreen}) sticks out vertically on ${key}: ${JSON.stringify([frame.x, frame.y, frame.width, frame.height])} out ${JSON.stringify([rect.x, rect.y, rect.width, rect.height])}`);
                        }
                        if (special) {
                            continue;
                        }
                        if (![frame.x, frame.y, frame.width, frame.height].every(isFinite)) {
                            fail("not finite " + key);
                        }
                        if (frame.width >= rect.width && frame.height >= rect.height) {
                            continue; // looks like a full-screen frame (known, left to KWin)
                        }
                        const parked = frame.y >= unionBottom - 1;
                        const area = desktop.tilingArea;
                        // a parked window is moved sideways to stay below its own output: its place in the strip is what is out of view
                        const placeX = (Workspace as MockWorkspace).placeInStrip(frame).x;
                        const visibleX = placeX < rectRight(area) - 0.5 && placeX + frame.width > area.x + 0.5;
                        const centre = frame.x + frame.width / 2;
                        if (parked && (centre < rect.x || centre >= rectRight(rect))) {
                            fail(`${client.caption} is parked below another output on ${key}: ${JSON.stringify([frame.x, frame.y, frame.width, frame.height])} out ${JSON.stringify([rect.x, rect.y, rect.width, rect.height])}`);
                        }
                        if (parked === visibleX && !(parked && !visibleX)) {
                            // visible in x but parked, or not visible and not parked
                            if (parked) { fail(`${client.caption} is parked but in view on ${key}: ${JSON.stringify([frame.x, frame.y, frame.width, frame.height])} out ${JSON.stringify([rect.x, rect.y, rect.width, rect.height])}`); }
                            if (rects.length > 1) { fail(`${client.caption} is out of view on ${key} but not parked: ${JSON.stringify([frame.x, frame.y, frame.width, frame.height])} out ${JSON.stringify([rect.x, rect.y, rect.width, rect.height])}`); }
                        }
                        if (!parked && (frame.y < rect.y - 1 || rectBottom(frame) > rectBottom(rect) + 1)) {
                            fail(`${client.caption} sticks out vertically on ${key}: ${JSON.stringify([frame.x, frame.y, frame.width, frame.height])} out ${JSON.stringify([rect.x, rect.y, rect.width, rect.height])}`);
                        }
                    }
                }
            }
        });
    }

    function runSeed(seed: number, steps: number) {
        const rnd = lcg(seed);
        const original = Math.random;
        Math.random = rnd;
        const { qtMock, workspaceMock, world } = init(getDefaultConfig());
        let last = "setup";
        const perScreen = seed % 2 === 0;
        if (perScreen) {
            workspaceMock.setPerScreenDesktops(true);
        }
        try {
            let layout = randomLayout(rnd, 2 + Math.floor(rnd() * 2));
            workspaceMock.setOutputs(...layout);
            const live: MockKwinClient[] = [];
            const shortcuts = ["focus-left", "focus-right", "focus-start", "focus-end", "column-move-left", "column-move-right",
                "focus-monitor-left", "focus-monitor-right", "focus-monitor-up", "focus-monitor-down", "focus-monitor-next",
                "column-move-to-monitor-left", "column-move-to-monitor-right", "column-move-to-monitor-up", "column-move-to-monitor-down",
                "window-move-to-monitor-right", "window-move-to-monitor-left", "window-move-left", "window-move-right", "window-toggle-floating",
                "column-width-set-1", "window-maximize-to-edges", "window-toggle-fullscreen", "desktop-next", "desktop-previous", "column-move-to-desktop-2", "window-move-to-desktop-1", "column-move-to-desktop-3"];
            for (let step = 0; step < steps; step++) {
                const roll = rnd();
                if (roll < 0.2 || live.length === 0) {
                    const [, rect] = layout[Math.floor(rnd() * layout.length)];
                    const [client] = workspaceMock.createClientsWithFrames(new MockQmlRect(rect.x + 20 + Math.floor(rnd() * 100), rect.y + 20 + Math.floor(rnd() * 100), 200 + Math.floor(rnd() * 500), 150 + Math.floor(rnd() * 300)));
                    live.push(client);
                    last = "open on " + client.output.name;
                } else if (roll < 0.28) {
                    const client = live.splice(Math.floor(rnd() * live.length), 1)[0];
                    workspaceMock.removeWindow(client);
                    last = "close";
                } else if (roll < 0.36) {
                    // resolution or scale change of one output
                    const i = Math.floor(rnd() * layout.length);
                    const [name, rect] = layout[i];
                    const scale = [1, 1.25, 1.5, 2][Math.floor(rnd() * 4)];
                    const w = Math.min(2560, Math.max(640, Math.round(rect.width * (rnd() < 0.5 ? 1 / scale : 1.2)))), h = Math.min(1440, Math.max(480, Math.round(rect.height * (rnd() < 0.5 ? 1 / scale : 1.2))));
                    workspaceMock.outputRects.set(name, new MockQmlRect(rect.x, rect.y, w, h));
                    layout = layout.map(l => l[0] === name ? [name, workspaceMock.outputRects.get(name)!] as [string, MockQmlRect] : l);
                    workspaceMock.virtualScreenSizeChanged.fire();
                    last = `resize ${name} to ${w}x${h}`;
                } else if (roll < 0.42 && workspaceMock.screens.length > 1) {
                    const victim = workspaceMock.screens[Math.floor(rnd() * workspaceMock.screens.length)].name;
                    const rect = workspaceMock.removeOutput(victim)!;
                    const to = workspaceMock.getOutputRect(workspaceMock.screens[0]);
                    for (const client of workspaceMock.windows) {
                        const frame = client.getFrameGeometryCopy();
                        if (frame.x + frame.width / 2 >= rect.x && frame.x + frame.width / 2 < rectRight(rect) && frame.y + frame.height / 2 >= rect.y && frame.y + frame.height / 2 < rectBottom(rect)) {
                            client.frameGeometry = new MockQmlRect(to.x + Math.min(frame.x - rect.x, Math.max(0, to.width - frame.width)), to.y + Math.min(frame.y - rect.y, Math.max(0, to.height - frame.height)), Math.min(frame.width, to.width), Math.min(frame.height, to.height));
                        }
                    }
                    workspaceMock.screensChanged.fire();
                    last = "unplug " + victim;
                    check(workspaceMock, world, `seed ${seed} step ${step} (${last})`);
                    // plug it back, maybe somewhere else
                    if (rnd() < 0.8) {
                        const placed = layout.find(l => l[0] === victim)![1];
                        workspaceMock.addOutput(victim, placed);
                        workspaceMock.screensChanged.fire();
                        last += " and replug";
                    } else {
                        layout = layout.filter(l => l[0] !== victim);
                    }
                } else {
                    const shortcut = shortcuts[Math.floor(rnd() * shortcuts.length)];
                    if (shortcut.startsWith("focus-monitor") || rnd() < 0.5) {
                        const target = live[Math.floor(rnd() * live.length)];
                        workspaceMock.activeWindow = target;
                    }
                    qtMock.fireShortcut(shortcut);
                    last = shortcut;
                }
                if (process.env.HUNT_TRACE) { console.log(step, last, JSON.stringify(workspaceMock.windows.map(w => [w.caption, w.output.name, w.fullScreen, w.getActualFrameGeometry().x, w.getActualFrameGeometry().y, w.getActualFrameGeometry().width, w.getActualFrameGeometry().height])), JSON.stringify([...workspaceMock.outputRects])); }
                check(workspaceMock, world, `seed ${seed} step ${step} (${last})`);
            }
        } finally {
            Math.random = original;
            try { world.destroy(); } catch (e) { /* the failure is the one to report */ }
        }
    }

    tests.register("HuntMon: random output layouts", 1, () => {
        const seeds = Number(process.env.HUNT_SEEDS ?? 20);
        const from = Number(process.env.HUNT_FROM ?? 1);
        for (let seed = from; seed < from + seeds; seed++) {
            runSeed(seed, Number(process.env.HUNT_STEPS ?? 150));
        }
    });
}
