// Minimal test harness for the pxseedloader tjs runtime.
//
// A test file exports `default async function(t)` and registers cases with
// `t.test(name, fn)`. An assertion throws, so a failure only fails its own
// case and the rest of the file keeps running.

export class AssertionError extends Error {
    constructor(message) {
        super(message);
        this.name = 'AssertionError';
    }
}

export function repr(value) {
    if (typeof value === 'bigint') return `${value}n`;
    if (typeof value === 'string') return JSON.stringify(value);
    if (value instanceof ArrayBuffer) return `ArrayBuffer(${value.byteLength})`;
    if (ArrayBuffer.isView(value)) return `${value.constructor.name}(${value.byteLength})`;
    try {
        return tjs.inspect(value);
    } catch (e) {
        return String(value);
    }
}

function fail(message, detail) {
    throw new AssertionError(detail === undefined ? message : `${message}\n         ${detail}`);
}

function bytesOf(value) {
    if (value instanceof ArrayBuffer) return new Uint8Array(value);
    if (ArrayBuffer.isView(value)) return new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
    throw new AssertionError(`expected a buffer, got ${repr(value)}`);
}

// The native bindings report a recoverable failure by returning an Error value
// instead of throwing it. Turn that into a real throw, so the current case
// aborts at the point of the failure.
export function unwrap(value) {
    if (value instanceof Error) throw value;
    return value;
}

export function createSuite(fileName) {
    return {
        fileName,
        total: 0,
        passed: 0,
        failed: 0,
        failures: [],

        async test(name, fn) {
            this.total++;
            const startedAt = Date.now();
            try {
                await fn();
                this.passed++;
                console.log(`  ok   ${name} (${Date.now() - startedAt}ms)`);
            } catch (err) {
                this.failed++;
                this.failures.push({ name, err });
                console.error(`  FAIL ${name} (${Date.now() - startedAt}ms)`);
                console.error(`       ${err !== null && err !== undefined && err.stack !== undefined ? err.stack : err}`);
            }
        },

        ok(value, message) {
            if (!value) fail(message ?? 'expected a truthy value', `actual: ${repr(value)}`);
        },

        eq(actual, expected, message) {
            if (!Object.is(actual, expected)) {
                fail(message ?? 'expected values to be equal', `actual: ${repr(actual)}, expected: ${repr(expected)}`);
            }
        },

        notEq(actual, expected, message) {
            if (Object.is(actual, expected)) {
                fail(message ?? 'expected values to differ', `both are ${repr(actual)}`);
            }
        },

        eqBytes(actual, expected, message) {
            const a = bytesOf(actual);
            if (a.length !== expected.length) {
                fail(message ?? 'expected buffers to have the same length', `actual: ${a.length}, expected: ${expected.length}`);
            }
            for (let i = 0; i < a.length; i++) {
                if (a[i] !== expected[i]) {
                    fail(message ?? 'expected buffers to be equal', `byte ${i} is ${a[i]}, expected ${expected[i]}`);
                }
            }
        },

        // Works for both sync functions and functions returning a promise.
        // `expected` can be a RegExp matched against the message, a string
        // contained in the message, or an Error constructor.
        async throws(fn, expected, message) {
            let thrown = null;
            try {
                await fn();
            } catch (err) {
                thrown = err;
            }
            if (thrown === null) {
                fail(message ?? 'expected the call to throw', 'it returned normally');
            }
            if (expected !== undefined && expected !== null) {
                const text = thrown !== null && thrown !== undefined && thrown.message !== undefined
                    ? String(thrown.message) : String(thrown);
                if (expected instanceof RegExp) {
                    if (!expected.test(text)) {
                        fail(message ?? `expected the error message to match ${expected}`, `actual message: ${JSON.stringify(text)}`);
                    }
                } else if (typeof expected === 'string') {
                    if (text.indexOf(expected) < 0) {
                        fail(message ?? `expected the error message to contain ${JSON.stringify(expected)}`, `actual message: ${JSON.stringify(text)}`);
                    }
                } else if (typeof expected === 'function') {
                    if (!(thrown instanceof expected)) {
                        fail(message ?? `expected an instance of ${expected.name}`, `actual: ${repr(thrown)} (${text})`);
                    }
                }
            }
            return thrown;
        }
    };
}
