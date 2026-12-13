// TLS/HTTPS support of the loader: the mbedtls binding
// (__pxprpc4tjs__.embedtlsSslFunc2026) is driven as a memory to memory record
// pump, which is how pxseed's fetch/WebSocket shims use it on txiki.js.
//
//   op 0      api size            op 1..5  client: new/readCipher/writeCipher/writePlain/readPlain
//   op 6..11  server: new/readCipher/writeCipher/writePlain/readPlain/handshake
//
// The identity is a throw-away self signed certificate in fixtures/.

import { unwrap } from './testlib.js';
import { loadIdentity, tlsRoundTrip } from './tls-helper.js';

export default async function (t) {
    const { crtPem, keyPem } = await loadIdentity(import.meta.dirname);
    const tls = (...args) => __pxprpc4tjs__.embedtlsSslFunc2026(...args);

    await t.test('the tls binding reports its api size', () => {
        const size = tls(0);
        t.ok(typeof size === 'number' && size >= 12, `unexpected api size: ${size}`);
    });

    await t.test('invalid object handles are rejected with TypeError', async () => {
        await t.throws(() => tls(2, 987654, new Uint8Array(16)), /invalid SslClient object index/);
        await t.throws(() => tls(7, 987654, new Uint8Array(16)), /invalid SslServer object index/);
    });

    await t.test('a broken certificate is reported instead of crashing', () => {
        const err = tls(6, 'not a certificate', 'not a key');
        t.ok(err instanceof Error, `expected an Error, got ${err}`);
        t.ok(String(err.message).length > 0, 'the error should carry a message');
    });

    await t.test('client and server handles are not interchangeable', async () => {
        const server = unwrap(tls(6, crtPem, keyPem));
        try {
            // The store validates the object kind, so a server handle is refused
            // by every client operation.
            await t.throws(() => tls(2, server, new Uint8Array(16)), /invalid SslClient object index/);
        } finally {
            __pxprpc4tjs__.freeObjStore(server);
        }
    });

    await t.test('a full loopback handshake exchanges application data', () => {
        const payload = new TextEncoder().encode('hello over tls');
        const reply = new TextEncoder().encode('hello from the server');
        const { serverRead, clientRead } = tlsRoundTrip(tls, crtPem, keyPem, payload, reply);
        t.eqBytes(serverRead, Array.from(payload), 'the server plaintext differs');
        t.eqBytes(clientRead, Array.from(reply), 'the client plaintext differs');
    });

    await t.test('a freed handle is refused instead of dereferenced', async () => {
        const server = unwrap(tls(6, crtPem, keyPem));
        __pxprpc4tjs__.freeObjStore(server);
        await t.throws(() => tls(9, server, new Uint8Array(4)), /invalid SslServer object index/);
    });
}
