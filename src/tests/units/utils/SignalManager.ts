tests.register("SignalManager: one throwing disconnect does not leave the rest connected", 1, () => {
    const disconnected: string[] = [];
    const throwing = {
        connect: () => {},
        disconnect: () => { throw new Error("already gone"); },
    };
    const normal = (name: string) => ({
        connect: () => {},
        disconnect: () => { disconnected.push(name); },
    });
    const manager = new SignalManager();
    manager.connect(throwing as any, () => {});
    manager.connect(normal("a") as any, () => {});
    manager.connect(normal("b") as any, () => {});
    manager.destroy();
    Assert.equalArrays(disconnected, ["a", "b"]);
    manager.destroy(); // idempotent, no second disconnect / no blocks
    Assert.equalArrays(disconnected, ["a", "b"]);
});
