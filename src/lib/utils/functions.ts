interface Number {
    round(this: number): number;
    floor(this: number): number;
    ceil(this: number): number;
}

Object.defineProperty(Number.prototype, "round", {
    value: function(this: number) {
        return Math.round(this);
    },
    writable: true,
    configurable: true,
    enumerable: false,
});

Object.defineProperty(Number.prototype, "floor", {
    value: function(this: number) {
        return Math.floor(this);
    },
    writable: true,
    configurable: true,
    enumerable: false,
});

Object.defineProperty(Number.prototype, "ceil", {
    value: function(this: number) {
        return Math.ceil(this);
    },
    writable: true,
    configurable: true,
    enumerable: false,
});

interface Function {
    partial<H extends any[], T extends any[], R>(
        this: (...args: [...H, ...T]) => R,
        ...head: H
    ) : (...tail: T) => R;
}

Object.defineProperty(Function.prototype, "partial", {
    value: function(this: any, ...head: any[]) {
        return (...tail: any[]) => this(...head, ...tail);
    },
    writable: true,
    configurable: true,
    enumerable: false,
});
