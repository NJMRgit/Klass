// `savedState` is what the previous run of the script saved (see Klass.saveState); empty on a first start
function init(savedState = "") {
    const config = loadConfig();
    return new Klass(config, new World(config, null, Klass.parseState(savedState)));
}
