class SignalManager {
    private connections: { signal: QSignal<any>, handler: (...args: any) => void }[];

    constructor() {
        this.connections = [];
    }

    public connect<T extends unknown[]>(signal: QSignal<T>, handler: (...args: [...T]) => void) {
        signal.connect(handler);
        this.connections.push({ signal: signal, handler: handler });
    }

    public destroy() {
        const connections = this.connections;
        this.connections = [];
        for (const connection of connections) {
            try {
                connection.signal.disconnect(connection.handler);
            } catch (error: any) {
                log("disconnect failed:", error);
            }
        }
    }
}
