function union<T>(array0: T[], array1: T[]) {
    const set = new Set([...array0, ...array1]);
    return [...set];
}

function uniq(sortedArray: any[]) {
    const filtered = [];
    let hasLast = false;
    let lastItem: any;
    for (const item of sortedArray) {
        if (!hasLast || item !== lastItem) {
            filtered.push(item);
            lastItem = item;
            hasLast = true;
        }
    }
    return filtered;
}

function mapGetOrInit<K, V>(map: Map<K, V>, key: K, defaultItem: V) {
    if (map.has(key)) {
        return map.get(key) as V;
    } else {
        map.set(key, defaultItem);
        return defaultItem;
    }
}

function findMinPositive<T>(items: T[], evaluate: (item: T) => number) {
    let bestScore = Infinity;
    let bestItem = undefined;
    for (const item of items) {
        const score = evaluate(item);
        if (score > 0 && score < bestScore) {
            bestScore = score;
            bestItem = item;
        }
    }
    return bestItem;
}
