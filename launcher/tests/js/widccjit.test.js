// widcc-jit bindings (__pxprpc4tjs__.widccjitFunc2026): compile C in process,
// resolve symbols, call them through the C ABI and read/write their memory.
//
//   op 0 api size, 1 newRuntime, 2 deleteRuntime, 3 addHostFunction,
//   4 addHostVariable, 5 lookup, 6 listSymbols, 7 setIncludePaths,
//   8 loadCode, 9 loadCodeFile, 10 unloadCode, 11 symbolAddress,
//   12 callFunction, 13 readMemory, 14 writeMemory

function num(value, what) {
    if (value instanceof Error) throw new Error(`${what}: ${value.message}`);
    return value;
}

const SOURCE = `
int add(int a, int b) { return a + b; }
long long add64(long long a, long long b) { return a + b; }
int g_counter = 0;
int bump(void) { return ++g_counter; }
`;

export default async function (t) {
    const w = (...args) => __pxprpc4tjs__.widccjitFunc2026(...args);

    await t.test('the widcc-jit binding reports its api size', () => {
        const size = w(0);
        t.ok(typeof size === 'number' && size >= 15, `unexpected api size: ${size}`);
    });

    await t.test('an unknown runtime handle is reported as null', () => {
        t.eq(w(5, 987654, 'add'), null);
    });

    await t.test('a runtime compiles C and calls it through the C ABI', () => {
        const rt = num(w(1), 'newRuntime');
        t.ok(rt >= 0, `newRuntime returned ${rt}`);
        const handles = [];
        try {
            num(w(7, rt, []), 'setIncludePaths');
            const mod = num(w(8, rt, '<pxseedloader-test>', SOURCE), 'loadCode');
            handles.push(mod);
            t.ok(mod >= 0, `loadCode returned ${mod}`);

            const sym = num(w(5, rt, 'add'), 'lookup(add)');
            handles.push(sym);
            t.ok(typeof sym === 'number' && sym >= 0, `lookup returned ${sym}`);

            // int add(int, int)
            t.eq(w(12, sym, 'ii', [2, 40], 'i')[0], 42);
            // 64 bit arguments and results
            const add64 = num(w(5, rt, 'add64'), 'lookup(add64)');
            handles.push(add64);
            t.eq(String(w(12, add64, 'll', [1n << 40n, 1n], 'l')[0]), String((1n << 40n) + 1n));
            // a void result yields a single undefined slot
            const bump = num(w(5, rt, 'bump'), 'lookup(bump)');
            handles.push(bump);
            const voidResult = w(12, bump, '', [], 'v');
            t.eq(voidResult.length, 1, 'a void result still returns one slot');
            t.eq(voidResult[0], undefined);
            t.eq(w(12, bump, '', [], 'i')[0], 2, 'the global counter must persist in the module');

            // symbols and their addresses
            const symbols = w(6, rt);
            t.ok(Array.isArray(symbols), 'listSymbols must return an array');
            t.ok(symbols.indexOf('add') >= 0, `add is missing from ${symbols.join(',')}`);
            const address = w(11, sym);
            t.eq(typeof address, 'bigint');
            t.ok(address > 0n, 'a function address must be non zero');

            // memory helpers work on that address
            const code = w(13, address, 8);
            t.eq(code.length, 8, 'readMemory should copy 8 bytes');

            // error paths
            const badCode = w(8, rt, '<bad>', 'int broken( {');
            t.ok(badCode instanceof Error, `a syntax error should be reported: ${badCode}`);
            const badArgc = w(12, sym, 'ii', [1], 'i');
            t.ok(badArgc instanceof Error, `an argument count mismatch should be reported: ${badArgc}`);
            const badType = w(12, sym, 'q', [1], 'i');
            t.ok(badType instanceof Error, `an unknown argument type should be reported: ${badType}`);
            const wrongHandle = w(12, rt, '', [], 'i');
            t.ok(wrongHandle instanceof Error, 'a runtime handle must not be accepted as a symbol');

            t.eq(w(10, mod), true, 'unloadCode should report true');
            t.eq(w(10, mod), false, 'a second unloadCode should report false');
        } finally {
            for (const h of handles) __pxprpc4tjs__.freeObjStore(h);
            num(w(2, rt), 'deleteRuntime');
            __pxprpc4tjs__.freeObjStore(rt);
        }
    });

    await t.test('the memory helpers validate their arguments', async () => {
        const badAddress = w(13, 0n, 4);
        t.ok(badAddress instanceof Error, `a null address should be reported: ${badAddress}`);
        const negative = w(13, 1n, -1);
        t.ok(negative instanceof Error, `a negative length should be reported: ${negative}`);
        // A rejected payload must throw instead of leaving a pending exception,
        // otherwise the next import()/eval in this context would fail.
        await t.throws(() => w(14, 1n, 'text'), TypeError);
        // The context is still usable afterwards.
        t.eq(w(0), 15, 'the binding must stay usable after a failed write');
    });
}
