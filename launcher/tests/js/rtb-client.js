// Minimal pxprpc client for the runtime bridge pipe, used by worker.test.js and
// stress.js. See section 11 of docs/byAI/pxseedloader-architecture-and-notes.md
// for the frame layout:
//
//   request  : u32 sessionId | i32 callableIndex | parameters
//   response : u32 sessionId | result      (a different sessionId means the call
//                                          was rejected, result is the text)
//   i32/i64 are little endian, strings are a varint length followed by UTF-8.
//   callableIndex -1 = getFunc(name), -2 = freeRef(index[]).

export const BRIDGE_PIPE = '/pxprpc/runtime_bridge/0';

export class PxpWriter {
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

export function int32Of(body) {
    return new DataView(body.buffer, body.byteOffset, body.byteLength).getInt32(0, true);
}

export class RtbClient {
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

    // Returns -1 for an unknown name, like the server does.
    async getFunc(name) {
        return int32Of(await this.call(-1, new TextEncoder().encode(name)));
    }

    close() {
        if (this.io !== 0n) __pxprpc4tjs__.ioClose(this.io);
        this.io = 0n;
    }
}
