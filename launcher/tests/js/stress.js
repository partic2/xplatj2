// Stress entry point: repeated create/free churn on the paths that allocate
// native handles and threads. Unlike the unit tests, this keeps one process
// alive and loops, which is what exposes handle reuse and teardown bugs.
//
//   tjsrun js/stress.js
//
// Exit code: 0 when every round passed, 1 otherwise, 3 on the watchdog.

import { createSuite, unwrap } from './testlib.js';
import { loadIdentity, tlsRoundTrip } from './tls-helper.js';
import { PxpWriter, RtbClient, int32Of } from './rtb-client.js';

const TLS_ROUNDS = 20;
const WIDCC_ROUNDS = 30;
const WORKER_CONNECTIONS = 2;
const WORKER_RUNTIMES = 10;
const TIMEOUT_MS = 300000;

const WIDCC_SOURCE = `
int add(int a, int b) { return a + b; }
int g_counter = 0;
int bump(void) { return ++g_counter; }
`;

const suite = createSuite('stress');

const watchdog = setTimeout(() => {
    console.error(`\nTIMEOUT: the stress run did not finish in ${TIMEOUT_MS}ms.`);
    tjs.exit(3);
}, TIMEOUT_MS);

addEventListener('unhandledrejection', (ev) => {
    console.error('unhandled rejection:', ev.reason);
    ev.preventDefault();
    tjs.exit(1);
});

async function tlsRounds() {
    await suite.test(`tls: ${TLS_ROUNDS} loopback handshakes`, async () => {
        const { crtPem, keyPem } = await loadIdentity(import.meta.dirname);
        const tls = (...args) => __pxprpc4tjs__.embedtlsSslFunc2026(...args);
        const payload = new TextEncoder().encode('stress payload');
        const reply = new TextEncoder().encode('stress reply');
        for (let i = 0; i < TLS_ROUNDS; i++) {
            const { serverRead, clientRead } = tlsRoundTrip(tls, crtPem, keyPem, payload, reply);
            suite.eqBytes(serverRead, Array.from(payload), `round ${i}: server plaintext`);
            suite.eqBytes(clientRead, Array.from(reply), `round ${i}: client plaintext`);
        }
    });
}

async function widccRounds() {
    await suite.test(`widcc-jit: ${WIDCC_ROUNDS} compile/call/unload cycles`, () => {
        const w = (...args) => __pxprpc4tjs__.widccjitFunc2026(...args);
        for (let i = 0; i < WIDCC_ROUNDS; i++) {
            const rt = unwrap(w(1));
            const handles = [];
            try {
                const mod = unwrap(w(8, rt, '<stress>', WIDCC_SOURCE));
                handles.push(mod);
                const add = unwrap(w(5, rt, 'add'));
                handles.push(add);
                const sum = w(12, add, 'ii', [2, 40], 'i');
                suite.ok(Array.isArray(sum) && sum[0] === 42, `round ${i}: add returned ${sum}`);
                // The module global must survive between calls and be reset by
                // the next loadCode.
                const bump = unwrap(w(5, rt, 'bump'));
                handles.push(bump);
                w(12, bump, '', [], 'i');
                const second = w(12, bump, '', [], 'i');
                suite.ok(Array.isArray(second) && second[0] === 2, `round ${i}: bump returned ${second}`);
                suite.eq(w(10, mod), true, `round ${i}: unloadCode`);
            } finally {
                for (const h of handles) __pxprpc4tjs__.freeObjStore(h);
                unwrap(w(2, rt));
                __pxprpc4tjs__.freeObjStore(rt);
            }
        }
    });
}

async function workerRounds() {
    await suite.test(`worker: ${WORKER_CONNECTIONS}x${WORKER_RUNTIMES} runtime create/run/free`, async () => {
        for (let c = 0; c < WORKER_CONNECTIONS; c++) {
            const client = RtbClient.connect();
            suite.ok(client !== null, `connection ${c}: pipeConnect failed`);
            if (client === null) return;
            try {
                const newRuntime = await client.getFunc('pxprpc_txikijs.NewRuntime');
                const runJs = await client.getFunc('pxprpc_txikijs.RunJs');
                suite.ok(newRuntime >= 0 && runJs >= 0, `connection ${c}: function lookup ${newRuntime}, ${runJs}`);
                for (let i = 0; i < WORKER_RUNTIMES; i++) {
                    const obj = int32Of(await client.call(newRuntime, new PxpWriter().int32(0).build()));
                    suite.ok(obj >= 0, `runtime ${i}: NewRuntime returned ${obj}`);
                    await client.call(runJs, new PxpWriter().int32(obj)
                        .string('globalThis.__n = (globalThis.__n | 0) + 1; undefined').build());
                    await client.call(runJs, new PxpWriter().int32(obj)
                        .string('if (globalThis.__n < 1) throw new Error("state lost"); undefined').build());
                    // Releasing the handle must also stop the runtime thread.
                    await client.call(-2, new PxpWriter().int32(obj).build());
                    await suite.throws(
                        () => client.call(runJs, new PxpWriter().int32(obj).string('1').build()),
                        /Invalid runtime object/,
                        `runtime ${i}: a freed handle was accepted`);
                }
            } finally {
                client.close();
            }
        }
    });
}

async function main() {
    await tlsRounds();
    await widccRounds();
    await workerRounds();
    clearTimeout(watchdog);
    console.log(`\n${suite.total - suite.failed}/${suite.total} stress rounds passed.`);
    tjs.exit(suite.failed > 0 ? 1 : 0);
}

main().catch((err) => {
    console.error('stress runner crashed:', err !== null && err !== undefined && err.stack !== undefined ? err.stack : err);
    tjs.exit(1);
});
