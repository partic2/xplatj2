// Worker communication: a JS runtime talks to the pxprpc runtime bridge over a
// named pipe and drives pxprpc_txikijs.*, which creates additional TJS runtimes
// ("workers") on their own threads with their own JS context.
//
// This is the same path pxseed's tjsenv.ts uses. The wire format lives in
// rtb-client.js.

import { PxpWriter, RtbClient, int32Of } from './rtb-client.js';

export default async function (t) {
    await t.test('the runtime bridge pipe accepts a connection', () => {
        const c = RtbClient.connect();
        t.ok(c !== null, 'pipeConnect(/pxprpc/runtime_bridge/0) returned 0n');
        c.close();
    });

    await t.test('getFunc reports an unknown name as -1', async () => {
        const c = RtbClient.connect();
        t.ok(c !== null, 'the runtime bridge pipe is not reachable');
        try {
            t.eq(await c.getFunc('pxseedloader.test.noSuchFunction'), -1);
        } finally {
            c.close();
        }
    });

    await t.test('a worker runtime runs JS on its own thread', async () => {
        const c = RtbClient.connect();
        t.ok(c !== null, 'the runtime bridge pipe is not reachable');
        try {
            const newRuntime = await c.getFunc('pxprpc_txikijs.NewRuntime');
            const runJs = await c.getFunc('pxprpc_txikijs.RunJs');
            t.ok(newRuntime >= 0 && runJs >= 0, `function lookup failed: ${newRuntime}, ${runJs}`);

            // NewRuntime(argc) -> object ref index
            const objIndex = int32Of(await c.call(newRuntime, new PxpWriter().int32(0).build()));
            t.ok(objIndex >= 0, `NewRuntime returned ${objIndex}`);

            // RunJs(obj, code) -> empty result; a JS exception rejects the call.
            await c.call(runJs, new PxpWriter().int32(objIndex)
                .string('globalThis.__workerProbe = 6 * 7; undefined').build());
            await c.call(runJs, new PxpWriter().int32(objIndex)
                .string('if (globalThis.__workerProbe !== 42) throw new Error("probe lost"); undefined').build());

            // The state lives in the worker context, not in this one.
            t.eq(typeof globalThis.__workerProbe, 'undefined',
                'the worker must not share globals with the caller runtime');

            const err = await t.throws(
                () => c.call(runJs, new PxpWriter().int32(objIndex)
                    .string('throw new Error("worker-error-marker")').build()),
                /worker-error-marker/, 'a worker exception must be reported to the caller');
            t.ok(err instanceof Error);

            // A stale handle is rejected by the runtime object itself.
            await t.throws(
                () => c.call(runJs, new PxpWriter().int32(987654).string('1').build()),
                /Invalid runtime object/);

            // Freeing the object stops and destroys the worker runtime.
            await c.call(-2, new PxpWriter().int32(objIndex).build());
            await t.throws(
                () => c.call(runJs, new PxpWriter().int32(objIndex).string('1').build()),
                /Invalid runtime object/);
        } finally {
            c.close();
        }
    });
}
