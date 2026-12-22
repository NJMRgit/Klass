// A call-count benchmark for the hot paths (not run by `make test`): KLASS_BENCH=1 PATTERN=Bench make test
// 3 desktops of 10 windows, some columns stacked or tabbed; every action reports its time and what it made Klass do.
if (process.env.KLASS_BENCH !== undefined) {
    tests.register("Bench: actions with 3 desktops of 10 windows", 1, () => {
        const config = getDefaultConfig();
        const { qtMock, workspaceMock, world } = init(config, { width: 1280, height: 720 });
        const originalLog = console.log;
        const counts: Record<string, number> = {};
        const count = (name: string) => { counts[name] = (counts[name] ?? 0) + 1; };
        const patch = (proto: any, method: string, name: string) => {
            const original = proto[method];
            proto[method] = function (this: any, ...args: any[]) { count(name); return original.apply(this, args); };
        };
        patch(Desktop.prototype, "arrange", "Desktop.arrange");
        patch(Column.prototype, "arrange", "Column.arrange");
        patch(Window.prototype, "arrange", "Window.arrange");
        patch(Column.prototype, "getMinWindowHeight", "getMinWindowHeight");
        patch(World.prototype as any, "update", "World.update");

        const perDesktop: MockKwinClient[][] = [];
        for (const desktop of workspaceMock.desktops.slice(0, 3)) {
            workspaceMock.currentDesktop = desktop;
            const clients = workspaceMock.createClients(10);
            perDesktop.push(clients);
            workspaceMock.activeWindow = clients[2];
            qtMock.fireShortcut("window-consume-or-expel-left"); // a stacked column
            workspaceMock.activeWindow = clients[6];
            qtMock.fireShortcut("window-consume-or-expel-left");
            qtMock.fireShortcut("column-display-tabbed");
        }
        workspaceMock.currentDesktop = workspaceMock.desktops[0];
        workspaceMock.activeWindow = perDesktop[0][0];

        const report: string[] = [];
        const run = (name: string, times: number, action: (i: number) => void) => {
            for (const key of Object.keys(counts)) { delete counts[key]; }
            const t0 = (process as any).hrtime();
            for (let i = 0; i < times; i++) { action(i); }
            const d = (process as any).hrtime(t0);
            const ms = d[0] * 1e3 + d[1] / 1e6;
            const per = (key: string) => ((counts[key] ?? 0) / times).toFixed(1);
            report.push(`${name.padEnd(28)} ${(ms / times).toFixed(3).padStart(8)} ms/op  update=${per("World.update")} deskArr=${per("Desktop.arrange")} colArr=${per("Column.arrange")} winArr=${per("Window.arrange")} minH=${per("getMinWindowHeight")}`);
        };
        run("focus-right/left", 40, i => qtMock.fireShortcut(i < 20 ? "focus-right" : "focus-left"));
        run("focus-down/up", 20, i => qtMock.fireShortcut(i % 2 === 0 ? "focus-down" : "focus-up"));
        run("column-width-increase", 20, () => qtMock.fireShortcut("column-width-increase"));
        run("window-height-increase", 20, () => qtMock.fireShortcut("window-height-increase"));
        run("desktop-next/previous", 20, i => qtMock.fireShortcut(i % 2 === 0 ? "desktop-next" : "desktop-previous"));
        const mover = perDesktop[0][9];
        workspaceMock.activeWindow = mover;
        run("drag step (tiled)", 1, () => {
            const step = new MockQmlPoint(5, 0);
            workspaceMock.moveWindow(mover, ...Array(60).fill(step));
        });
        counts["x"] = 0;
        run("open+close window", 10, () => {
            const [added] = workspaceMock.createClients(1);
            workspaceMock.removeWindow(added);
        });
        report.push(`(drag row = 60 pointer steps in one op)`);
        originalLog(report.join("\n"));
    });
}
