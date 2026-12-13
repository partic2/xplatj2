// Worker communication: a JS runtime talks to the pxprpc runtime bridge over a
// named pipe and drives pxprpc_txikijs.*, which creates additional TJS runtimes
// ("workers") on their own threads with their own JS context.
//
// This is the same path pxseed's tjsenv.ts uses; the wire format is small
// enough to speak directly here:
//
//   request  : u32 sessionId | i32 callableIndex | parameters
//   response : u32 sessionId | result      (a different sessionId means the
//                                          call was rejected, result is the text)
//   i32/i64 are little endian, strings are a varint length followed by UTF-8.
//   callableIndex -1 = getFunc(name), -2 = freeRef(index[]).

const BRIDGE_PIPE = '/pxprpc/runtime_bridge/0';

class PxpWriter {
    constructor() {
        this.bytes = [];
    }
    int32(value) {
        const b = new Uint8Array(4);
        new DataView(b.buffer).setInt32(0, value, true);
        this.bytes.push(...b);
        return this;
    }
    string(value) {
        const utf8 = new TextEncoder().encode(value);
        if (utf8.length >= 0xff) {
            const b = new Uint8Array(4);
            new DataView(b.buffer).setUint32(0, utf8.length, true);
            this.bytes.push(0xff, ...b);
        } else {
            this.bytes.push(utf8.length);
        }
        this.bytes.push(...utf8);
        return this;
    }
    build() {
        return new Uint8Array(this.bytes);
    }
}

class RtbClient {
    constructor(io) {
        this.io = io;
        this.nextSid = 0x100;
    }

    static connect() {
        const io = __pxprpc4tjs__.pipeConnect(BRIDGE_PIPE);
        return io === 0n || io === 0 ? null : new RtbClient(io);
    }

    async send(bytes) {
        const copy = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
        const err = __pxprpc4tjs__.ioSend(this.io, copy);
        if (err !== undefined) throw new Error(`ioSend failed: ${err}`);
    }

    receive() {
        return new Promise((resolve, reject) => {
            __pxprpc4tjs__.ioReceive(this.io, (buf) => {
                if (typeof buf === 'string') reject(new Error(buf));
                else resolve(new Uint8Array(buf));
            });
        });
    }

    async call(callableIndex, params) {
        const sid = this.nextSid++;
        const frame = new Uint8Array(8 + params.length);
        const dv = new DataView(frame.buffer);
        dv.setUint32(0, sid, true);
        dv.setInt32(4, callableIndex, true);
        frame.set(params, 8);
        await this.send(frame);
        const resp = await this.receive();
        const rv = new DataView(resp.buffer, resp.byteOffset, resp.byteLength);
        const body = resp.subarray(4);
        if (rv.getUint32(0, true) !== sid) throw new Error(new TextDecoder().decode(body));
        return body;
    }

    async getFunc(name) {
        const body = await this.call(-1, new TextEncoder().encode(name));
        return new DataView(body.buffer, body.byteOffset, body.byteLength).getInt32(0, true);
    }

    close() {
        if (this.io !== 0n) __pxprpc4tjs__.ioClose(this.io);
        this.io = 0n;
    }
}

function int32Of(body) {
    return new DataView(body.buffer, body.byteOffset, body.byteLength).getInt32(0, true);
}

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
            const freeArg = new PxpWriter().int32(objIndex).build();
            await c.call(-2, freeArg);
            await t.throws(
                () => c.call(runJs, new PxpWriter().int32(objIndex).string('1').build()),
                /Invalid runtime object/);
        } finally {
            c.close();
        }
    });
}
