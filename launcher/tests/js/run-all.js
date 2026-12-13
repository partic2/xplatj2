// Entry point of the pxseedloader JS unit tests.
//
// Run it with the test runner (see launcher/tests/tjsrun.c):
//   tjsrun js/run-all.js
//
// The process exit code is 0 when every case passed, 1 on failures and 3 when
// the whole suite hit the watchdog timeout.

import { createSuite } from './testlib.js';

const testFiles = [
    './basics.test.js',
    './pxprpc4tjs.test.js',
    './bootassets.test.js',
    './tcpserver.test.js',
    './tls.test.js',
    './widccjit.test.js',
    './worker.test.js'
];

const TIMEOUT_MS = 120000;

addEventListener('unhandledrejection', (ev) => {
    console.error('unhandled rejection:', ev.reason);
    ev.preventDefault();
    // A leaked rejection means some async case is unaccounted for.
    tjs.exit(1);
});

const watchdog = setTimeout(() => {
    console.error(`\nTIMEOUT: the suite did not finish in ${TIMEOUT_MS}ms.`);
    tjs.exit(3);
}, TIMEOUT_MS);

async function runFile(file, stats) {
    let mod;
    try {
        mod = await import(file);
    } catch (err) {
        console.error(`  FAIL cannot import ${file}`);
        console.error(`       ${err !== null && err !== undefined && err.stack !== undefined ? err.stack : err}`);
        stats.total++;
        stats.failed++;
        return;
    }
    const suite = createSuite(file);
    try {
        await mod.default(suite);
    } catch (err) {
        console.error(`  FAIL ${file} crashed`);
        console.error(`       ${err !== null && err !== undefined && err.stack !== undefined ? err.stack : err}`);
        suite.total++;
        suite.failed++;
    }
    stats.total += suite.total;
    stats.failed += suite.failed;
}

async function main() {
    const stats = { total: 0, failed: 0 };
    for (const file of testFiles) {
        console.log(`\n[${file}]`);
        await runFile(file, stats);
    }
    clearTimeout(watchdog);
    console.log(`\n${stats.total - stats.failed}/${stats.total} cases passed.`);
    if (stats.failed > 0) {
        console.error(`${stats.failed} case(s) failed.`);
    }
    tjs.exit(stats.failed > 0 ? 1 : 0);
}

main().catch((err) => {
    console.error('test runner crashed:', err !== null && err !== undefined && err.stack !== undefined ? err.stack : err);
    tjs.exit(1);
});
