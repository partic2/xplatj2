// The JS assets that pxseedloader imports at startup must be resolvable from
// the data dir that pxprpc_PxseedLoader::tjsstart() passes to
// SetTjsStartupDir().

const core = globalThis[Symbol.for('tjs.internal.core')];

function joinPath(dir, name) {
    return `${dir.replace(/[\\/]+$/, '')}/${name}`;
}

async function readText(path) {
    return new TextDecoder().decode(await tjs.readFile(path));
}

export default async function (t) {
    const dataDir = core.__startupdir;

    await t.test('the tjs startup dir is the pxseedloader data dir', () => {
        t.eq(typeof dataDir, 'string');
        t.ok(dataDir !== undefined && dataDir.length > 0, `the startup dir is empty: ${dataDir}`);
    });

    await t.test('tjs-initialize is imported from the data dir', async () => {
        const text = await readText(joinPath(dataDir, 'tjs-initialize/all.js'));
        t.ok(text.indexOf('./core/index.js') >= 0, 'all.js should import core/index.js');
    });

    await t.test('boot0.js imports txikirun.js', async () => {
        const text = await readText(joinPath(dataDir, 'boot0.js'));
        t.ok(text.indexOf('txikirun.js') >= 0, 'boot0.js should import txikirun.js');
    });

    await t.test('the loader entry of the data dir is importable', async () => {
        const url = joinPath(dataDir, 'pxseed/www/txikirun.js').replace(/\\/g, '/');
        const mod = await import(url);
        t.eq(typeof mod.main, 'function');
    });

    await t.test('require.js is shipped next to txikirun.js', async () => {
        const text = await readText(joinPath(dataDir, 'pxseed/www/require.js'));
        t.ok(text.length > 0, 'require.js should not be empty');
    });
}
