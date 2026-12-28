tests.register("gotoDesktop: a nested switch restores the outer cause and output", 1, () => {
    const config = getDefaultConfig();
    const { workspaceMock } = init(config);
    const original = workspaceMock.setCurrentDesktopForScreen.bind(workspaceMock);
    const desktop0 = workspaceMock.desktops[0];
    const desktop1 = workspaceMock.desktops[1];
    let nested = false;
    (workspaceMock as any).setCurrentDesktopForScreen = (desktop: KwinDesktop, output: Output) => {
        original(desktop, output);
        if (!nested) {
            nested = true;
            gotoDesktop(desktop0, "inner", output);
            Assert.equal(desktopCause, "outer", { message: "the inner call's finally must not clear the outer cause" });
            Assert.equal(klassSwitchOutput, output.name);
        }
    };
    try {
        gotoDesktop(desktop1, "outer", workspaceMock.activeScreen);
        Assert.equal(desktopCause, null);
        Assert.equal(klassSwitchOutput, null);
    } finally {
        (workspaceMock as any).setCurrentDesktopForScreen = original;
    }
});
