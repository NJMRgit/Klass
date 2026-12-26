// scales widths so they add up to availableSpace exactly, keeping their ratios where min/max allow
function fitProportional(availableSpace: number, items: { width: number, min: number, max: number }[]) {
    const weight = (i: number) => Math.max(items[i].width, 1);
    const sizes = items.map(() => 0);
    const fixed = items.map(() => false);
    let space = availableSpace;
    // water filling: if the ratio sizes break the limits, pin only the side that is
    // violated more (by total amount) and scale the rest again
    for (let pass = 0; pass <= items.length; pass++) {
        let total = 0;
        items.forEach((_, i) => { if (!fixed[i]) total += weight(i); });
        if (total === 0) break;
        let tooSmall = 0;
        let tooBig = 0;
        items.forEach((item, i) => {
            if (fixed[i]) return;
            const wanted = weight(i) * space / total;
            if (wanted < item.min) tooSmall += item.min - wanted;
            if (wanted > item.max) tooBig += wanted - item.max;
        });
        if (tooSmall === 0 && tooBig === 0) {
            items.forEach((_, i) => { if (!fixed[i]) sizes[i] = weight(i) * space / total; });
            break;
        }
        const pinMin = tooSmall >= tooBig;
        items.forEach((item, i) => {
            if (fixed[i]) return;
            const wanted = weight(i) * space / total;
            if ((pinMin && wanted < item.min) || (!pinMin && wanted > item.max)) {
                sizes[i] = pinMin ? item.min : item.max;
                fixed[i] = true;
                space -= sizes[i];
            }
        });
    }

    // whole pixels: floor everything, then hand the leftover out one by one where max allows
    const result = sizes.map(Math.floor);
    let left = Math.round(availableSpace) - result.reduce((a, b) => a + b, 0);
    for (let i = 0; left > 0 && i < result.length * 2; i++) {
        const k = i % result.length;
        if (result[k] + 1 <= items[k].max) { result[k]++; left--; }
    }
    return result;
}
