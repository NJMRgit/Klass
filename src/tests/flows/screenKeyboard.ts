// the on-screen keyboard (issue 174): KWin makes the window that is typed into shorter while the keyboard is up, and again
// whenever the window moves, and gives it its old place back when the keyboard goes
{
    const top = 350;

    function openKeyboard(workspaceMock: MockWorkspace, client: MockKwinClient) {
        const keyboard = new MockKwinClient(new MockQmlRect(screen.x, top, screen.width, rectBottom(screen) - top));
        keyboard.inputMethod = true;
        keyboard.normalWindow = false;
        workspaceMock.windows.push(keyboard);
        workspaceMock.windowAdded.fire(keyboard);
        const restore = client.getFrameGeometryCopy();
        let shrinks = 0;
        let shrinking = false;
        const shrink = () => {
            if (shrinking || keyboard.hidden) {
                return;
            }
            shrinking = true;
            if (++shrinks < 100) {
                client.frameGeometry = new MockQmlRect(restore.x, tilingArea.y, restore.width, top - tilingArea.y);
            }
            shrinking = false;
        };
        client.frameGeometryChanged.connect(shrink);
        shrink();
        return {
            shrinks: () => shrinks,
            close: (restores: boolean) => {
                keyboard.hidden = true;
                keyboard.hiddenChanged.fire();
                if (restores) {
                    client.frameGeometry = restore;
                }
            },
        };
    }

    for (const restores of [true, false]) {
        tests.register(`On-screen keyboard: the window gets its height back when it closes (KWin restores it: ${restores})`, 3, () => {
            const { qtMock, workspaceMock } = init(getDefaultConfig());
            const [client, other] = workspaceMock.createClientsWithWidths(300, 300);
            workspaceMock.activeWindow = client;
            const before = client.getFrameGeometryCopy();
            const keyboard = openKeyboard(workspaceMock, client);
            Assert.assert(rectBottom(client.getFrameGeometryCopy()) <= top, { message: "KWin's room for the keyboard is left alone" });
            // a relayout while the keyboard is up
            qtMock.fireShortcut("focus-right");
            qtMock.fireShortcut("focus-left");
            Assert.assert(keyboard.shrinks() < 10, { message: "Kiri and KWin do not fight over the window: " + keyboard.shrinks() });
            keyboard.close(restores);
            Assert.equalRects(client.getFrameGeometryCopy(), before, { message: "the whole height again" });
            qtMock.fireShortcut("focus-right");
            Assert.equalRects(client.getFrameGeometryCopy(), before, { message: "and it stays" });
            Assert.equal(other.getFrameGeometryCopy().height, before.height);
        });
    }
}
