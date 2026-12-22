// Translation of the texts the script shows. The lookup itself is done by main.qml (KWin's i18nd with Klass's own
// domain "klass", messages in po/ and installed as klass.mo); until it sets a translator (tests, the docs generators) the
// English text is used as it is. %1, %2, ... in a text are filled with the arguments here, so the translation can move
// them around. tools/i18n-extract.sh reads the texts from these calls: write them as plain string literals.
type Translator = (context: string, text: string, plural: string, count: number) => string;

let translator: Translator|null = null;

function setTranslator(newTranslator: Translator|null) {
    translator = newTranslator;
}

function fillPlaceholders(text: string, args: unknown[]) {
    return args.length === 0 ? text : text.replace(/%(\d)/g, (match, n) => args[Number(n) - 1] === undefined ? match : String(args[Number(n) - 1]));
}

// a text of the user interface
function tr(text: string, ...args: unknown[]): string {
    return fillPlaceholders(translator === null ? text : translator("", text, "", 0), args);
}

// the same with a context for the translators: what the text is and where it is shown, for words that mean different
// things in different places
function trc(context: string, text: string, ...args: unknown[]): string {
    return fillPlaceholders(translator === null ? text : translator(context, text, "", 0), args);
}

// a text with a number: `singular` is used for 1, `plural` otherwise (more forms in languages that have them); %1 is the count
function trp(singular: string, plural: string, count: number, ...args: unknown[]): string {
    const text = translator === null ? (count === 1 ? singular : plural) : translator("", singular, plural, count);
    return fillPlaceholders(text, [count, ...args]);
}

// marks a text for translation without translating it now (a table built before the translator is set); translate it
// later with tr()
function trNoop(text: string): string {
    return text;
}

// the language the texts are in now: "en" when there is no translation of Klass for the user's language
function trLanguage(): string {
    return trc("The ISO code of the language of this translation, two letters, keep it as it is in English only", "en");
}
