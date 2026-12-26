tests.register("Client state: a state that fails to build is not destroyed twice", 1, () => {
    let destroyed = 0;
    const old: ClientState.State = { destroy: () => { destroyed++; } };
    const manager = new ClientState.Manager(old);
    let thrown = false;
    try {
        manager.setState(() => { throw new Error("kwin gave no output"); }, FocusPassing.Type.None);
    } catch (error) {
        thrown = true;
    }
    Assert.assert(thrown);
    manager.destroy(FocusPassing.Type.None); // the window closes
    Assert.equal(destroyed, 1);
    // and the window can be given a state again
    const next: ClientState.State = { destroy: () => { destroyed++; } };
    manager.setState(() => next, FocusPassing.Type.None);
    Assert.assert(manager.getState() === next);
});
