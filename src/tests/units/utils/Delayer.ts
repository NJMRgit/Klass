tests.register("Delayer: destroy stops the timer and later run/stop are no-ops", 1, () => {
    const config = getDefaultConfig();
    init(config);
    const fired: string[] = [];
    const timer = new Delayer(10, () => fired.push("fired"));
    MockQmlTimer.deferred = true;
    try {
        timer.run();
        timer.destroy();
        timer.run(); // must not restart a destroyed QML timer
        timer.stop();
        MockQmlTimer.flush();
        Assert.equalArrays(fired, []);
        timer.destroy(); // idempotent
    } finally {
        MockQmlTimer.deferred = false;
        MockQmlTimer.flush();
    }
});
