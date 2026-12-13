// Contract of the "__pxprpc4tjs__" bridge that pxprpc-txikijs injects into the
// tjs runtime. Everything here runs without a Java/host pipe, so only the
// argument validation and the invalid-io paths are covered.

const receiverError = /invalid __pxprpc4tjs__ receiver/;

export default async function (t) {
    await t.test('the bridge is injected with all entries', () => {
        t.eq(typeof __pxprpc4tjs__, 'object');
        for (const name of ['pipeConnect', 'ioSend', 'ioReceive', 'ioReceiveBlock', 'ioClose', 'accessMemory',
            'freeObjStore', 'embedtlsSslFunc2026', 'widccjitFunc2026']) {
            t.eq(typeof __pxprpc4tjs__[name], 'function', `${name} should be a function`);
        }
    });

    await t.test('a call without the bridge receiver throws TypeError', async () => {
        await t.throws(() => {
            const unbound = __pxprpc4tjs__.freeObjStore;
            unbound(0);
        }, receiverError, 'an unbound call must be rejected');
        await t.throws(() => __pxprpc4tjs__.ioClose.call({}, 0n), receiverError, 'a foreign receiver must be rejected');
    });

    await t.test('pipeConnect returns 0n for an unknown pipe server', () => {
        t.eq(__pxprpc4tjs__.pipeConnect('pxseedloader-test-no-such-pipe'), 0n);
        t.eq(__pxprpc4tjs__.pipeConnect(123), 0n, 'a non string name must not crash');
    });

    await t.test('ioSend rejects a payload that is not an ArrayBuffer', async () => {
        await t.throws(() => __pxprpc4tjs__.ioSend(0n, 'not a buffer'), TypeError);
        await t.throws(() => __pxprpc4tjs__.ioSend(0n, new Uint8Array(4)), TypeError);
    });

    await t.test('ioSend and ioReceiveBlock report an invalid io instead of crashing', () => {
        t.eq(__pxprpc4tjs__.ioSend(0n, new ArrayBuffer(0)), 'Invalid io.');
        t.eq(__pxprpc4tjs__.ioReceiveBlock(0n), 'Invalid io.');
    });

    await t.test('ioClose(0n) is a no-op', () => {
        t.eq(__pxprpc4tjs__.ioClose(0n), undefined);
    });

    await t.test('freeObjStore ignores out of range indexes', () => {
        t.eq(__pxprpc4tjs__.freeObjStore(-1), undefined);
        t.eq(__pxprpc4tjs__.freeObjStore(2147483647), undefined);
    });

    await t.test('accessMemory rejects a null or a negative range', async () => {
        await t.throws(() => __pxprpc4tjs__.accessMemory(0n, 0), /invalid memory range/);
        await t.throws(() => __pxprpc4tjs__.accessMemory(0n, -1), /invalid memory range/);
    });
}
