class Delayer {
    private timer: QmlTimer | null;

    constructor(delay: number, f: () => void) {
        this.timer = initQmlTimer();
        if (this.timer !== null) {
            this.timer.interval = delay;
            this.timer.triggered.connect(f);
        }
    }

    public run() {
        if (this.timer !== null) {
            this.timer.restart();
        }
    }

    public stop() {
        if (this.timer !== null) {
            this.timer.stop();
        }
    }

    public destroy() {
        const timer = this.timer;
        this.timer = null;
        if (timer !== null) {
            try {
                timer.destroy();
            } catch (e) {
                // the QML parent is already gone while the script unloads
            }
        }
    }
}

function initQmlTimer() {
    try {
        const timer = Qt.createQmlObject(
            `import QtQuick 6.0
            Timer {}`,
            qmlBase,
        ) as QmlTimer;
        return typeof timer?.restart === "function" ? timer : null;
    } catch (e) {
        return null; // no QML parent: the script is being unloaded
    }
}
