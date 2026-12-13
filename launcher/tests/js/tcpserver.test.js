// pxprpc_PxseedLoader::initPxseedEnviron() starts a pxprpc tcp server on
// 127.0.0.1, trying 2048, 4096, 8192, ... until a port is free.
//
// The exact port depends on what else runs on the machine, so this test only
// checks that one port of that sequence accepts a connection.

const PORTS = [];
for (let port = 2048; port < 20480; port += 2048) {
    PORTS.push(port);
}

export default async function (t) {
    await t.test('a pxprpc tcp server is listening in the port sequence', async () => {
        let conn = null;
        let port = null;
        for (const candidate of PORTS) {
            try {
                conn = await tjs.connect('tcp', '127.0.0.1', candidate);
                port = candidate;
                break;
            } catch (err) {
                // Connection refused: no server bound this port.
            }
        }
        t.notEq(port, null, `no pxprpc tcp server found in ${PORTS.join(',')}`);
        conn.close();
    });
}
