// Helpers for the mbedtls binding. It is a memory to memory record pump: a TLS
// conversation is just moving ciphertext between two handles, which is how
// pxseed's fetch/WebSocket shims use it on txiki.js.

import { unwrap } from './testlib.js';

const CIPHER_BUF_SIZE = 65536;
const PLAIN_BUF_SIZE = 4096;
const MAX_ROUNDS = 64;

export async function loadIdentity(dir) {
    return {
        crtPem: new TextDecoder().decode(await tjs.readFile(dir + '/fixtures/tls-server.crt')),
        keyPem: new TextDecoder().decode(await tjs.readFile(dir + '/fixtures/tls-server.key'))
    };
}

// Runs a full handshake plus one payload in each direction and returns the
// plaintexts that came out on both ends. Throws when the binding reports an
// error, so a failure aborts at the exact op.
export function tlsRoundTrip(tls, crtPem, keyPem, clientPayload, serverPayload) {
    const cipher = new Uint8Array(CIPHER_BUF_SIZE);
    const plain = new Uint8Array(PLAIN_BUF_SIZE);
    const server = unwrap(tls(6, crtPem, keyPem));
    const client = unwrap(tls(1, 'pxseedloader.test'));
    try {
        const pumpC2S = () => {
            let n;
            while ((n = unwrap(tls(2, client, cipher))) > 0) {
                tls(8, server, cipher.subarray(0, n));
            }
        };
        const pumpS2C = () => {
            let n;
            while ((n = unwrap(tls(7, server, cipher))) > 0) {
                tls(3, client, cipher.subarray(0, n));
            }
        };

        // 1. Let the client produce the handshake records and its payload.
        let wrote = 0;
        for (let i = 0; i < MAX_ROUNDS && wrote === 0; i++) {
            wrote = unwrap(tls(4, client, clientPayload));
            pumpC2S();
            unwrap(tls(11, server));
            pumpS2C();
        }
        if (wrote === 0) throw new Error('the client did not send its payload');

        // 2. The server must decrypt exactly that payload.
        let serverLen = 0;
        for (let i = 0; i < MAX_ROUNDS && serverLen === 0; i++) {
            serverLen = unwrap(tls(10, server, plain));
            if (serverLen < 0) throw new Error(`server readPlain failed: ${serverLen}`);
            if (serverLen === 0) {
                pumpC2S();
                unwrap(tls(11, server));
                pumpS2C();
            }
        }
        if (serverLen !== clientPayload.length) {
            throw new Error(`the server read ${serverLen} of ${clientPayload.length} bytes`);
        }
        const serverRead = plain.slice(0, serverLen);

        // 3. And the reverse direction.
        let wroteBack = 0;
        for (let i = 0; i < MAX_ROUNDS && wroteBack === 0; i++) {
            wroteBack = unwrap(tls(9, server, serverPayload));
            pumpS2C();
            if (wroteBack === 0) {
                pumpC2S();
                unwrap(tls(11, server));
                pumpS2C();
            }
        }
        if (wroteBack === 0) throw new Error('the server did not send its payload');

        let clientLen = 0;
        for (let i = 0; i < MAX_ROUNDS && clientLen === 0; i++) {
            clientLen = unwrap(tls(5, client, plain));
            if (clientLen === 0) {
                pumpC2S();
                unwrap(tls(11, server));
                pumpS2C();
            }
        }
        if (clientLen !== serverPayload.length) {
            throw new Error(`the client read ${clientLen} of ${serverPayload.length} bytes`);
        }
        return { serverRead, clientRead: plain.slice(0, clientLen) };
    } finally {
        __pxprpc4tjs__.freeObjStore(client);
        __pxprpc4tjs__.freeObjStore(server);
    }
}
