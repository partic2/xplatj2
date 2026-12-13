// TLS/HTTPS support of the loader: the mbedtls binding
// (__pxprpc4tjs__.embedtlsSslFunc2026) is driven as a memory to memory record
// pump, which is how pxseed's fetch/WebSocket shims use it on txiki.js.
//
//   op 0      api size            op 1..5  client: new/readCipher/writeCipher/writePlain/readPlain
//   op 6..11  server: new/readCipher/writeCipher/writePlain/readPlain/handshake
//
// The identity is a throw-away self signed certificate in fixtures/.

function num(value) {
    if (value instanceof Error) throw value;
    return value;
}

export default async function (t) {
    const dir = import.meta.dirname;
    const crtPem = new TextDecoder().decode(await tjs.readFile(dir + '/fixtures/tls-server.crt'));
    const keyPem = new TextDecoder().decode(await tjs.readFile(dir + '/fixtures/tls-server.key'));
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
        const server = num(tls(6, crtPem, keyPem));
        t.ok(server >= 0, `newSslServer failed: ${server}`);
        try {
            // The store validates the object kind, so a server handle is refused
            // by every client operation.
            await t.throws(() => tls(2, server, new Uint8Array(16)), /invalid SslClient object index/);
        } finally {
            __pxprpc4tjs__.freeObjStore(server);
        }
    });

    await t.test('a full loopback handshake exchanges application data', async () => {
        const server = num(tls(6, crtPem, keyPem));
        const client = num(tls(1, 'pxseedloader.test'));
        t.ok(server >= 0 && client >= 0, `handles: server=${server}, client=${client}`);

        const cipher = new Uint8Array(65536);
        const plain = new Uint8Array(4096);
        const payload = new TextEncoder().encode('hello over tls');

        // client -> server
        const pumpC2S = () => {
            let n;
            let moved = 0;
            while ((n = num(tls(2, client, cipher))) > 0) {
                tls(8, server, cipher.subarray(0, n));
                moved += n;
            }
            return moved;
        };
        // server -> client
        const pumpS2C = () => {
            let n;
            let moved = 0;
            while ((n = num(tls(7, server, cipher))) > 0) {
                tls(3, client, cipher.subarray(0, n));
                moved += n;
            }
            return moved;
        };

        try {
            // 1. Let the client produce the handshake records and the payload.
            let wrote = 0;
            for (let i = 0; i < 64 && wrote === 0; i++) {
                wrote = num(tls(4, client, payload));
                pumpC2S();
                num(tls(11, server));
                pumpS2C();
            }
            t.ok(wrote > 0, 'the client did not send the payload within 64 rounds');

            // 2. The server must decrypt exactly that payload.
            let got = 0;
            for (let i = 0; i < 64 && got === 0; i++) {
                got = num(tls(10, server, plain));
                if (got < 0) throw new Error(`server readPlain failed: ${got}`);
                if (got === 0) {
                    pumpC2S();
                    num(tls(11, server));
                    pumpS2C();
                }
            }
            t.eq(got, payload.length, 'the server plaintext length differs');
            t.eqBytes(plain.subarray(0, got), Array.from(payload));

            // 3. And the reverse direction.
            const reply = new TextEncoder().encode('hello from the server');
            let wroteBack = 0;
            for (let i = 0; i < 64 && wroteBack === 0; i++) {
                wroteBack = num(tls(9, server, reply));
                pumpS2C();
                if (wroteBack === 0) {
                    pumpC2S();
                    num(tls(11, server));
                    pumpS2C();
                }
            }
            t.ok(wroteBack > 0, 'the server did not send the reply within 64 rounds');

            let readBack = 0;
            for (let i = 0; i < 64 && readBack === 0; i++) {
                readBack = num(tls(5, client, plain));
                if (readBack === 0) {
                    pumpC2S();
                    num(tls(11, server));
                    pumpS2C();
                }
            }
            t.eq(readBack, reply.length, 'the client plaintext length differs');
            t.eqBytes(plain.subarray(0, readBack), Array.from(reply));
        } finally {
            __pxprpc4tjs__.freeObjStore(client);
            __pxprpc4tjs__.freeObjStore(server);
        }

        // A freed handle is refused by the kind/range check, not dereferenced.
        await t.throws(() => tls(9, server, plain), /invalid SslServer object index/);
    });
}
