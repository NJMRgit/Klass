tests.register("LinkedList: duplicate inserts, self moves and invalid indexes", 1, () => {
    const list = new LinkedList<number>();
    list.insertEnd(1);
    list.insertEnd(2);
    list.insertEnd(3);
    Assert.equal(list.length(), 3);

    let duplicateRejected = false;
    try {
        list.insertStart(2);
    } catch (error) {
        duplicateRejected = true;
    }
    Assert.equal(duplicateRejected, true);
    Assert.equalArrays(Array.from(list.iterator()), [1, 2, 3]);
    Assert.equal(list.length(), 3);

    // getItemAtIndex rejects negative and non-integer indexes instead of returning the first item
    Assert.equal(list.getItemAtIndex(-1), null);
    Assert.equal(list.getItemAtIndex(1.5), null);
    Assert.equal(list.getItemAtIndex(0), 1);
    Assert.equal(list.getItemAtIndex(3), null);
    Assert.equal(list.getItemAtIndex(NaN), null);

    // moving an item after itself is a no-op
    list.move(2, 2);
    Assert.equalArrays(Array.from(list.iterator()), [1, 2, 3]);
    Assert.equalArrays(Array.from(list.iteratorReverse()), [3, 2, 1]);

    // a missing prevItem must not detach the item first
    let missingRejected = false;
    try {
        list.move(2, 99);
    } catch (error) {
        missingRejected = true;
    }
    Assert.equal(missingRejected, true);
    Assert.equal(list.length(), 3);
    Assert.equalArrays(Array.from(list.iterator()), [1, 2, 3]);

    list.move(3, null);
    Assert.equalArrays(Array.from(list.iterator()), [3, 1, 2]);
    list.move(1, 3);
    Assert.equalArrays(Array.from(list.iterator()), [3, 1, 2]);
    list.move(2, 1);
    Assert.equalArrays(Array.from(list.iterator()), [3, 1, 2]);
});
