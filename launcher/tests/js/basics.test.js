// Runtime basics: pxseedloader must provide a modern ES environment, plus the
// "tjs" global that the tjs runtime imports from the data dir.

export default async function (t) {
    await t.test('BigInt is available', () => {
        t.eq(typeof 1n, 'bigint');
        t.eq(9007199254740993n + 2n, 9007199254740995n);
    });

    await t.test('SharedArrayBuffer is available', () => {
        t.eq(typeof SharedArrayBuffer, 'function');
        const shared = new SharedArrayBuffer(8);
        new Int32Array(shared)[0] = 42;
        t.eq(new Int32Array(shared)[0], 42);
    });

    await t.test('TextEncoder and TextDecoder round trip', () => {
        const bytes = new TextEncoder().encode('pxseed');
        t.eqBytes(bytes, [0x70, 0x78, 0x73, 0x65, 0x65, 0x64]);
        t.eq(new TextDecoder().decode(bytes), 'pxseed');
    });

    await t.test('structuredClone copies an object', () => {
        const src = { a: 1, b: [2, 3] };
        const copy = structuredClone(src);
        t.eq(copy.a, 1);
        t.eq(copy.b[1], 3);
        copy.b[1] = 4;
        t.eq(src.b[1], 3, 'the copy must not alias the source');
    });

    await t.test('the tjs global is initialized from the data dir', () => {
        t.eq(typeof tjs, 'object');
        t.eq(typeof tjs.readFile, 'function');
        t.eq(typeof tjs.exit, 'function');
        t.ok(typeof tjs.pid === 'number' && tjs.pid > 0, 'tjs.pid should be a positive number');
    });

    await t.test('ES module import works from the script dir', async () => {
        const mod = await import('./fixtures/module-hello.js');
        t.eq(mod.hello('pxseed'), 'hello pxseed');
    });

    await t.test('promises and timers work', async () => {
        const value = await new Promise((resolve) => setTimeout(() => resolve(7), 10));
        t.eq(value, 7);
    });
}
