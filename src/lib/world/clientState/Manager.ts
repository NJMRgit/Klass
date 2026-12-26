namespace ClientState {
    export class Manager {
        private state: State;

        constructor(initialState: State) {
            this.state = initialState;
        }

        public setState(constructNewState: () => State, passFocus: FocusPassing.Type) {
            if (this.state instanceof Shell) {
                return; // Plasma's own windows stay as they are
            }
            this.state.destroy(passFocus);
            // the old state is gone: if the new one cannot be built, the window is left to KWin, and the old state is
            // not destroyed a second time when the window closes
            try {
                this.state = constructNewState();
            } catch (error) {
                this.state = new Released();
                throw error;
            }
        }

        public getState() {
            return this.state;
        }

        public destroy(passFocus: FocusPassing.Type) {
            this.state.destroy(passFocus);
        }
    }

    // the window of a state that failed to start: nothing of Klass is left on it
    class Released implements State {
        public destroy(passFocus: FocusPassing.Type) {}
    }

    export interface State {
        destroy(passFocus: FocusPassing.Type): void;
    }
}
