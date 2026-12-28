// niri's title and app-id are Rust `regex` crate patterns that match anywhere in the string. RustRegex turns one into a
// JavaScript RegExp (with the u flag) so that a pattern written for niri means the same here: inline flags like (?i),
// \A and \z, (?P<name>...), \x{...}, POSIX classes like [[:alpha:]], \pL, and the punctuation escapes Rust allows.
// What JavaScript cannot express (class intersection, \b{start}, flags that apply to a part of the pattern only) throws
// or, for flags, applies to the whole pattern.
namespace RustRegex {
    export const MAX_PATTERN_LENGTH = 4096;
    export const MAX_TEXT_LENGTH = 4096;

    const jsSyntax = "^$\\.*+?()[]{}|/";

    const posixClasses: Record<string, string> = {
        alnum: "0-9A-Za-z", alpha: "A-Za-z", ascii: "\\x00-\\x7F", blank: " \\t", cntrl: "\\x00-\\x1F\\x7F",
        digit: "0-9", graph: "!-~", lower: "a-z", print: " -~", punct: "!-\\/:-@\\[-`{-~", space: " \\t\\r\\n\\v\\f",
        upper: "A-Z", word: "0-9A-Za-z_", xdigit: "0-9A-Fa-f",
    };

    const generalCategories = new Set([
        "L", "Lu", "Ll", "Lt", "Lm", "Lo", "LC", "M", "Mn", "Mc", "Me", "N", "Nd", "Nl", "No", "P", "Pc", "Pd", "Ps", "Pe",
        "Pi", "Pf", "Po", "S", "Sm", "Sc", "Sk", "So", "Z", "Zs", "Zl", "Zp", "C", "Cc", "Cf", "Cs", "Co", "Cn",
        "Letter", "Lowercase_Letter", "Uppercase_Letter", "Number", "Decimal_Number", "Punctuation", "Symbol", "Separator",
        "Mark", "Other", "Alphabetic", "White_Space", "Emoji", "Lowercase", "Uppercase", "ASCII", "Any",
    ]);

    function unicodeProperty(name: string, negated: boolean) {
        let property = name;
        if (property.startsWith("^")) {
            negated = !negated;
            property = property.substring(1);
        }
        const eq = property.indexOf("=");
        if (eq < 0 && !generalCategories.has(property)) {
            property = "Script=" + property;
        }
        return (negated ? "\\P{" : "\\p{") + property + "}";
    }

    function hex(code: number) {
        return "\\u{" + code.toString(16) + "}";
    }

    // One escape at `i` (pointing at the backslash). Returns the JavaScript text and the index after it.
    function escape(pattern: string, i: number, inClass: boolean): [string, number] {
        const c = pattern[i + 1];
        if (c === undefined) {
            throw new Error("trailing backslash");
        }
        switch (c) {
        case "A":
            return ["^", i + 2];
        case "z":
            return ["$", i + 2];
        case "a":
            return ["\\x07", i + 2];
        case "x": {
            if (pattern[i + 2] === "{") {
                const end = pattern.indexOf("}", i);
                if (end < 0) {
                    throw new Error("unclosed \\x{");
                }
                return [hex(parseInt(pattern.substring(i + 3, end), 16)), end + 1];
            }
            return ["\\x" + pattern.substr(i + 2, 2), i + 4];
        }
        case "u":
        case "U": {
            const length = c === "u" ? 4 : 8;
            if (pattern[i + 2] === "{") {
                const end = pattern.indexOf("}", i);
                if (end < 0) {
                    throw new Error("unclosed \\u{");
                }
                return [hex(parseInt(pattern.substring(i + 3, end), 16)), end + 1];
            }
            return [hex(parseInt(pattern.substr(i + 2, length), 16)), i + 2 + length];
        }
        case "p":
        case "P": {
            if (pattern[i + 2] === "{") {
                const end = pattern.indexOf("}", i);
                if (end < 0) {
                    throw new Error("unclosed \\p{");
                }
                return [unicodeProperty(pattern.substring(i + 3, end), c === "P"), end + 1];
            }
            return [unicodeProperty(pattern[i + 2], c === "P"), i + 3];
        }
        case "d": case "D": case "w": case "W": case "s": case "S":
        case "n": case "r": case "t": case "f": case "v":
            return ["\\" + c, i + 2];
        case "b": case "B":
            if (inClass) {
                throw new Error("\\b in a class");
            }
            if (pattern[i + 2] === "{") {
                throw new Error("\\b{...} is not supported");
            }
            return ["\\" + c, i + 2];
        case "<":
            return ["\\b(?=\\w)", i + 2];
        case ">":
            return ["\\b(?<=\\w)", i + 2];
        default:
            if (jsSyntax.includes(c) || (inClass && c === "-")) {
                return ["\\" + c, i + 2];
            }
            if (/[0-9A-Za-z]/.test(c)) {
                throw new Error("unsupported escape \\" + c);
            }
            return [c, i + 2]; // an escaped punctuation character is just that character
        }
    }

    // Reads the flags of a group opening at `i` ("(?" already seen at i, i+1). Returns null when it is not a flag group.
    function readFlags(pattern: string, i: number) {
        const match = /^\(\?([imsUuxR]*)(?:-([imsUuxR]*))?([:)])/.exec(pattern.substring(i));
        return match === null ? null : { on: match[1], off: match[2] ?? "", end: match[3], length: match[0].length };
    }

    // Checks a JavaScript regex source for constructs that make the backtracking engine take exponential time on
    // window-controlled text: a quantified group that itself contains a quantifier ((a+)+) or an alternation
    // ((a|aa)+). Rust's regex crate guarantees linear time; rejecting these keeps Klass from freezing KWin's main thread.
    function assertSafeSource(source: string) {
        if (source.length > MAX_PATTERN_LENGTH * 4) {
            throw new Error("pattern is too long");
        }
        let i = 0;
        const n = source.length;

        function readQuantifier(): string | null {
            if (i >= n) {
                return null;
            }
            const c = source[i];
            if (c === "*" || c === "+" || c === "?") {
                i++;
                if (source[i] === "?") {
                    i++;
                }
                return c;
            }
            if (c === "{") {
                const match = /^\{(\d+)(?:,(\d*))?\}/.exec(source.substring(i));
                if (match !== null) {
                    i += match[0].length;
                    if (source[i] === "?") {
                        i++;
                    }
                    return match[0];
                }
            }
            return null;
        }

        function skipClass(): boolean {
            i++; // [
            if (source[i] === "^") {
                i++;
            }
            if (source[i] === "]") {
                i++;
            }
            while (i < n && source[i] !== "]") {
                if (source[i] === "\\") {
                    i += 2;
                } else {
                    i++;
                }
            }
            if (i >= n) {
                throw new Error("unclosed class");
            }
            i++; // ]
            return readQuantifier() !== null;
        }

        function skipEscape(): boolean {
            i++; // backslash
            if (i >= n) {
                throw new Error("trailing backslash");
            }
            const c = source[i];
            if ((c === "p" || c === "P" || c === "u" || c === "x" || c === "{") && source[i + 1] === "{") {
                const end = source.indexOf("}", i + 2);
                if (end < 0) {
                    throw new Error("unclosed escape");
                }
                i = end + 1;
            } else {
                i++;
            }
            return readQuantifier() !== null;
        }

        function parseGroup(depth: number): { hasQuantifier: boolean, hasAlternation: boolean } {
            if (depth > 100) {
                throw new Error("regex is nested too deeply");
            }
            // the caller has consumed "("
            if (source[i] === "?") {
                i++;
                if (source[i] === ":" || source[i] === "=" || source[i] === "!") {
                    i++;
                } else if (source[i] === "<" && (source[i + 1] === "=" || source[i + 1] === "!")) {
                    i += 2;
                } else if (source[i] === "<") {
                    const end = source.indexOf(">", i + 2);
                    if (end < 0) {
                        throw new Error("unclosed group name");
                    }
                    i = end + 1;
                } else {
                    throw new Error("unsupported group");
                }
            }
            let hasQuantifier = false;
            let hasAlternation = false;
            let closed = false;
            while (i < n) {
                const c = source[i];
                if (c === "|") {
                    hasAlternation = true;
                    i++;
                    continue;
                }
                if (c === ")") {
                    i++;
                    closed = true;
                    break;
                }
                if (c === "(") {
                    i++;
                    const inner = parseGroup(depth + 1);
                    if (inner.hasQuantifier) {
                        hasQuantifier = true;
                    }
                    if (inner.hasAlternation) {
                        hasAlternation = true;
                    }
                    const q = readQuantifier();
                    if (q !== null) {
                        if (inner.hasQuantifier) {
                            throw new Error("nested quantifier is not supported (can backtrack exponentially)");
                        }
                        if (inner.hasAlternation) {
                            throw new Error("a quantified alternation is not supported (can backtrack exponentially)");
                        }
                        hasQuantifier = true;
                    }
                    continue;
                }
                if (c === "[") {
                    if (skipClass()) {
                        hasQuantifier = true;
                    }
                    continue;
                }
                if (c === "\\") {
                    if (skipEscape()) {
                        hasQuantifier = true;
                    }
                    continue;
                }
                if (c === "*" || c === "+" || c === "?" || c === "{") {
                    i++;
                    continue;
                }
                i++;
                if (readQuantifier() !== null) {
                    hasQuantifier = true;
                }
            }
            if (!closed) {
                throw new Error("unclosed group");
            }
            return { hasQuantifier, hasAlternation };
        }

        while (i < n) {
            const c = source[i];
            if (c === "|") {
                i++;
                continue;
            }
            if (c === ")") {
                throw new Error("unmatched )");
            }
            if (c === "(") {
                i++;
                const group = parseGroup(1);
                const q = readQuantifier();
                if (q !== null) {
                    if (group.hasQuantifier) {
                        throw new Error("nested quantifier is not supported (can backtrack exponentially)");
                    }
                    if (group.hasAlternation) {
                        throw new Error("a quantified alternation is not supported (can backtrack exponentially)");
                    }
                }
                continue;
            }
            if (c === "[") {
                skipClass();
                continue;
            }
            if (c === "\\") {
                skipEscape();
                continue;
            }
            if (c === "*" || c === "+" || c === "?" || c === "{") {
                i++;
                continue;
            }
            i++;
            readQuantifier();
        }
    }

    // Compiles a JavaScript-syntax regex after checking its length and backtracking safety.
    export function compileJs(source: string, flags = ""): RegExp {
        if (typeof source !== "string") {
            throw new Error("pattern must be a string");
        }
        if (source.length > MAX_PATTERN_LENGTH) {
            throw new Error("pattern is too long");
        }
        assertSafeSource(source);
        return new RegExp(source, flags);
    }

    // whether a string is short enough to be handed to a matcher
    export function isSafeText(text: string) {
        return typeof text === "string" && text.length <= MAX_TEXT_LENGTH;
    }

    export function translate(pattern: string): { source: string, flags: string } {
        if (typeof pattern !== "string") {
            throw new Error("pattern must be a string");
        }
        if (pattern.length > MAX_PATTERN_LENGTH) {
            throw new Error("pattern is too long");
        }
        let flags = "u";
        let verbose = false;
        let out = "";
        let i = 0;
        const n = pattern.length;
        let inClass = false;
        let bodyStarted = false;
        while (i < n) {
            const c = pattern[i];
            if (c === "\\") {
                const [text, next] = escape(pattern, i, inClass);
                out += text;
                i = next;
            } else if (inClass) {
                if (c === "[") {
                    const posix = /^\[:(\^?)([a-z]+):\]/.exec(pattern.substring(i));
                    if (posix === null || posixClasses[posix[2]] === undefined) {
                        throw new Error("nested classes are not supported");
                    }
                    if (posix[1] === "^") {
                        throw new Error("negated POSIX classes are not supported");
                    }
                    out += posixClasses[posix[2]];
                    i += posix[0].length;
                } else if (c === "]") {
                    inClass = false;
                    out += c;
                    i++;
                } else if (c === "&" && pattern[i + 1] === "&" || c === "~" && pattern[i + 1] === "~" || c === "-" && pattern[i + 1] === "-") {
                    throw new Error("class set operations are not supported");
                } else {
                    out += c;
                    i++;
                }
            } else if (c === "[") {
                inClass = true;
                out += c;
                i++;
                if (pattern[i] === "^") {
                    out += "^";
                    i++;
                }
                if (pattern[i] === "]") {
                    out += "\\]"; // a ] right after the opening bracket is a literal
                    i++;
                }
            } else if (c === "(" && pattern[i + 1] === "?") {
                if (pattern.startsWith("(?:", i)) {
                    bodyStarted = true;
                    out += "(?:";
                    i += 3;
                } else {
                    const flagGroup = readFlags(pattern, i);
                    if (flagGroup !== null) {
                        if (flagGroup.end === ":" && (flagGroup.on !== "" || flagGroup.off !== "")) {
                            throw new Error("scoped flags are not supported");
                        }
                        if (flagGroup.off !== "") {
                            throw new Error("flags that turn off (-) are not supported");
                        }
                        if (flagGroup.end === ":") {
                            // "(?:" was handled above; an empty flag group cannot be scoped
                            throw new Error("scoped flags are not supported");
                        }
                        if (bodyStarted) {
                            throw new Error("inline flags must be at the start of the pattern");
                        }
                        for (const flag of flagGroup.on) {
                            if (flag === "i" || flag === "m" || flag === "s") {
                                if (!flags.includes(flag)) {
                                    flags += flag;
                                }
                            } else if (flag === "x") {
                                verbose = true;
                            } else if (flag === "U" || flag === "R") {
                                throw new Error("unsupported flag " + flag);
                            }
                        }
                        i += flagGroup.length;
                    } else if (pattern.startsWith("(?P<", i) || (pattern.startsWith("(?<", i) && pattern[i + 3] !== "=" && pattern[i + 3] !== "!")) {
                        bodyStarted = true;
                        const nameEnd = pattern.indexOf(">", i);
                        if (nameEnd < 0) {
                            throw new Error("unclosed group name");
                        }
                        out += "("; // names are only for lookups, which a match test never does
                        i = nameEnd + 1;
                    } else {
                        throw new Error("unsupported group " + pattern.substr(i, 4));
                    }
                }
            } else if (verbose && /\s/.test(c)) {
                i++;
            } else if (verbose && c === "#") {
                const end = pattern.indexOf("\n", i);
                i = end < 0 ? n : end + 1;
            } else {
                bodyStarted = true;
                out += c;
                i++;
            }
        }
        if (inClass) {
            throw new Error("unclosed class");
        }
        return { source: out, flags: flags };
    }

    // The pattern as a RegExp for a search anywhere in a string (never global, so `test` keeps no state)
    export function compile(pattern: string): RegExp {
        if (typeof pattern !== "string") {
            throw new Error("pattern must be a string");
        }
        if (pattern.length > MAX_PATTERN_LENGTH) {
            throw new Error("pattern is too long");
        }
        const { source, flags } = translate(pattern);
        if (source.length > MAX_PATTERN_LENGTH * 4) {
            throw new Error("pattern is too long");
        }
        assertSafeSource(source);
        return new RegExp(source, flags);
    }
}
