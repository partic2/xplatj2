# pxseedloader — Architecture & Engineering Notes

A concise map of how `pxplatj2` / `pxseedloader` fits together, plus the rules and
pitfalls that are easy to get wrong when touching it.

All paths below are relative to the repository root unless stated otherwise.

---

## 1. What it is

`pxseedloader` is a native **application loader**: it embeds a JavaScript runtime
(txiki.js / QuickJS) and exposes it to an external host (Java on desktop and
Android, or nothing on desktop-standalone) over **pxprpc**, a small
bidirectional RPC protocol.

The JS side of the product (the `pxseed` project) is shipped as plain `.js`
assets. `pxseedloader` is only responsible for:

* starting a JS runtime inside the process,
* importing the entry module (`res/boot0.js`),
* exposing native + Java capabilities to that JS runtime over pxprpc,
* hosting additional JS runtimes ("workers") on request.

---

## 2. Repository map

| Path | Role |
| --- | --- |
| `launcher/launcher.c` | Tiny C `main()`. Sets cwd, prepares `./data`, `dlopen`s `libpxprpc_rtbridge`, calls the loader entry. |
| `launcher/tests/tjsrun.c` | Test runner: same bootstrap as `launcher.c`, but imports the JS file given on the command line (section 11). |
| `launcher/tests/js/` | JS unit tests for the loader (`run-all.js`, `testlib.js`, `*.test.js`). |
| `launcher/CMakeLists.txt` | Builds `launcher`, `tjsrun`, plus libuv / SDL / widcc-jit / txiki.js / simpleffi / `pxprpc_rtbridge` from `deps/`. |
| `launcher/build.sh`, `launcher/build_config.txt` | Developer entry point; just runs `pxseed-cli ... defaultBuild()`. The config file is evaluated as **JavaScript**. |
| `deps/PxpRpc/runtime_bridge/` | `pxprpc_rtbridge`: the DLL that hosts the uv loop, the module table and the pipe/TCP transports. |
| `pxprpc-modules/pxprpc-pxseedloader/init.hpp` | The loader module itself (`pxprpc_PxseedLoader.*` RPCs, `xplat_tjsloader_start_once`). |
| `pxprpc-modules/pxprpc-txikijs/` | txiki.js runtime module: `pxprpc_txikijs.*` RPCs + the `__pxprpc4tjs__` native object used from JS. |
| `commonj/src/main/assets/` | Content that becomes the process `data/` directory (`res/boot0.js`, `res/pxseed/...`, `res/tjs-initialize`). |
| `android-project/` | Android host: JNI client, `MainActivity`, `PxprpcService`, `ApiServer`, Android capability modules. |
| `javase-project/` | Desktop JVM host: loads the native library, registers a Java pipe server, starts `ApiServer`. |
| `deps/` | Vendored third-party libraries, cloned by `deps/pull_deps.py` (not part of the build outputs). |

---

## 3. Runtime topology

```
               (option A: standalone)                     (option B: JVM/Android host)
            +---------------------+                    +---------------------------+
            | launcher.exe (C)    |                    | Java app / Android app    |
            |  dlopen rtbridge    |                    |  JNI -> libpxprpc_rtbridge|
            +----------+----------+                    +-------------+-------------+
                       |                                             |
                       v                                             v
            +------------------------------------------------------------------+
            | libpxprpc_rtbridge  (one instance per process)                   |
            |  * host uv loop  (= pxprpc_pipe_executor target)  [host thread]   |
            |  * module registry: pxprpc_PxseedLoader / pxprpc_txikijs ...      |
            |  * TCP server 127.0.0.1:2048.. (found by scanning +2048)          |
            |  * named pipe servers (one per JS runtime / worker)               |
            +------+--------------------------------------------+--------------+
                   |                                            |
       runInNewThread()                                   pipe / TCP
                   v                                            |
      +----------------------------------+                      |
      | TJS runtime thread #0            |<---------------------+
      |  own uv loop, QuickJS context    |   pxprpc over pipe
      |  __pxprpc4tjs__ native bridge    |
      |  imports res/boot0.js            |
      +---------------+------------------+
                      | pxprpc_txikijs.NewRuntime (RPC)
                      v
      +----------------------------------+
      | TJS runtime thread #1..n         |   created on demand
      +----------------------------------+
```

Key idea: **one "host" thread owns all pxprpc state**, while each JS runtime
lives on **its own thread with its own uv loop**. Anything crossing between them
must go through an explicit posting primitive (section 6).

---

## 4. Boot sequences

### 4.1 Desktop, standalone

1. `launcher.c`: `chdir` to the executable directory, create `./data`.
2. If `./data/pxseedloader-flags.txt` is missing, copy the whole `./res` tree
   into `./data` (`fs_copy_tree` in `launcher/fs_copy.c`, native Win32/POSIX
   implementation). If it is still missing → `return 1`.
3. `dlopen("libpxprpc_rtbridge")` → `pxprpc_rtbridge_host_ensureInited()` →
   `xplat_tjsloader_start_once(1)`.
4. `xplat_tjsloader_start_once(wait)`:
   * `pxprpc_PxseedLoader::init()` — registers RPCs, sets `processTag` = pid,
     computes `pxseedLoaderDataDir` from `uv_exepath()`, starts the TCP RPC
     server, fills `hostFlags` with the compiler/platform macros.
   * `tjsstart()` — `pxprpc_txikijs::init()`,
     `SetTjsStartupDir(pxseedLoaderDataDir)`, create a `TjsRuntimeWrap`, and on
     its JS thread import `<data>/boot0.js` through
     `tjsstartWithScript(<path>, exitOnImportError)`.
   * optionally `waitForPxseedLoaderExit()` (semaphore).
   * The import snippet is `import("<json-escaped path>").catch(...)`, so a
     failing entry module is printed by JS instead of failing silently. The
     standalone test runner passes `exitOnImportError = true` and exits 1; the
     `boot0.js` path keeps the legacy "print, then wait" behaviour.
5. `res/boot0.js` imports `./pxseed/www/txikirun.js` and calls
   `main('pxseedServer2023/pxseedloaderentry')`. `txikirun.js` (TypeScript
   source: `pxseed/source/partic2/tjshelper/tjsenv.ts`) opens the pipe to the
   host, publishes itself as an RPC endpoint, and keeps the loop alive.

### 4.2 Desktop, JVM host (`javase-project`) 

THIS HOST is not used and maybe removed in future.

`NativeHelper.loadNativeLibrary()` → `NativeHelper.ensureRtbInited()` →
`RuntimeBridgeUtils.ensureInit()` → `RuntimeBridgeUtils.registerJavaPipeServer()`
→ `ApiServer.start()`. Java then drives `pxprpc_PxseedLoader.*` and
`pxprpc_txikijs.*` as ordinary RPC clients, so the JS runtime is a *child* of the
Java process, not of `launcher.exe`.

### 4.3 Android (`android-project`)

1. The app loads `libpxprpc_rtbridge.so` through JNI.
2. `AssetsCopy` copies the APK assets into the app data dir, then calls
   `pxprpc_PxseedLoader.setAndroidInitInfo(dataDir, sdkInt, processTag)`.
   That RPC **must be the first call**: it sets `pxseedLoaderDataDir`, optionally
   overrides `processTag`, **redirects stdout/stderr** to
   `data/stdout_<tag>.txt` / `data/stderr_<tag>.txt`, and starts the TCP server.
3. `MainActivity` (or `PxprpcService` for the service process) calls
   `pxprpc_PxseedLoader.tjsstart`.
4. `loadNodeJSAndroid` is available to embed a `libnode.so` on top of the same
   process, running `res/pxseed/www/noderun.js`.

Because the activity and the service are two processes sharing the same data
directory, every file the loader creates is suffixed with `processTag`.

---

## 5. Build pipeline

```
launcher/build.sh
  -> pxseed-cli "await (await import('partic2/packageManager/pxseedloaderbuilder')).defaultBuild()"
       -> PxseedLoaderBuilder.build()
            * evaluate launcher/build_config.txt as JS: new Function('c', text)(builder)
            * write commonj/.../res/pxseedloader-flags.txt (build timestamp etc.)
            * preparePxseedJsCoreEnviron(): copy deps/txiki.js/src/js -> res/tjs-initialize,
              copy pxseed www bundles -> commonj/.../res/pxseed/www/...
            * android: cmake (NDK) per ABI -> jniLibs, then gradle assembleRelease
            * desktop: cmake per toolchain in desktopBuildToolchains
                 -> launcher/build/<toolchain-name>/
                 -> copy to launcher/build/<toolchain-name>_release/
                    (launcher, SDL3.dll, libpxprpc_rtbridge.*, and the whole
                     commonj/src/main/assets tree, i.e. res/ + data layout)
```

Notes:

* `build_config.txt` is **code**, not an ini file: `c.desktopBuildToolchains`,
  `c.androidBuild`, `c.skipDepsCheck`, `c.debugBuild`, `c.AndroidHome`, … are
  plain JS assignments on the builder instance.
* The source tree can be overridden with `PXSEEDLOADER_SOURCE_DIR`; otherwise it
  clones `https://gitee.com/partic/xplatj2.git` into
  `partic2/packageManager/data/pxseedloadersource`.
* `deps/` is refreshed from `deps/pull_deps.py` on every build (`git clone` or
  `git pull --rebase`). Local edits under `deps/` will be disturbed; set
  `skipDepsCheck=true` while working there.
* The output directory is what you run: `<toolchain>_release/launcher.exe` +
  `data/res` (the assets tree).
* The release copy uses a fixed file list (`launcher`, `launcher.exe`,
  `SDL3.dll`, `libpxprpc_rtbridge.*`), so `tjsrun.exe` stays in the build dir
  (`launcher/build/<toolchain>/`). Run it with `--data <toolchain>_release/data`
  or copy it (plus `js/`) next to `data/` yourself (section 11).

---

## 6. Module system (`pxprpc_rtbridge`)

* `runtime_bridge/CMakeLists.txt` seeds `PXPRPC_RTBRIDGE_MODULES_DIRS` with its
  own `c-modules` (built-ins: `pxprpc_rtbridge_base`, `pxprpc_libuv_rpc`), and
  `launcher/CMakeLists.txt` appends `pxprpc-modules/`.
* A module is an *immediate subdirectory* of a modules dir that contains a
  `def.cmake` (the list is globbed as `<mod_dir>/*/def.cmake`). Each such
  directory is also added to the include path, which is why modules are included
  as `<pxprpc-txikijs/init.hpp>`. The CMake function is:

  ```cmake
  pxprpc_rtbridge_add_module(<entry-function> <source-to-include>)
  # e.g. pxprpc_rtbridge_add_module(pxprpc_PxseedLoader::init init.hpp)
  ```

* CMake generates `__gen_pxprpc_rtbridge_mod_include_list2026.hpp` which
  `pxprpc_rtbridge_mod.hpp` includes from `pxprpc_rtbridge_host.cpp`.
  **Therefore all modules are compiled into a single translation unit** and each
  module's `init()` is called once during `pxprpc_rtbridge_host_ensureInited()`.
* A module registers RPC functions as free-form strings in
  `pxprpc::defaultFuncMap`, e.g.

  ```cpp
  pxprpc::defaultFuncMap.add(
      (new pxprpc::NamedFunctionPPImpl1())->init("pxprpc_txikijs.RunJs", handler));
  ```

  The name is the only contract; the JS/Java side looks it up by string, so
  renaming a function silently breaks clients (the client gets "function not
  found" at call time, not at build time).
* Cross-module C++ includes are normal (e.g. `pxprpc-pxseedloader` includes
  `pxprpc-txikijs/init.hpp`), which is why the single-TU rule matters.
* `pxprpc_rtbridge_base` (under `runtime_bridge/c-modules`) is the shared header
  bundle every module includes: `pxprpc_rtbridge.h`,
  `pxprpc_rtbridge_host.hpp`, `pxprpc_ext.hpp` (`iopp`), `pxprpc_pp.hpp` (typed
  function helpers). It is itself a module, so code can live there too.

---

## 7. Threading contract

### 7.1 Threads

| Thread | Owns | May touch |
| --- | --- | --- |
| Host thread (`pxprpc_rtbridge_host::uvloop`) | pxprpc servers/clients, pipes, sockets, `AsyncReturn` objects | all pxprpc APIs |
| JS runtime thread (one per `TjsRuntimeWrap`) | QuickJS context, its own uv loop (`TJS_Run`) | JS values, `objStore`, its own `openedConn` |
| libuv pool (`threadPoolRun`) | blocking work (TLS, crypto) | must post everything back |

### 7.2 Posting primitives

```cpp
// any thread -> host thread
pxprpc_rtbridge_host::postRunnable(fn);

// host/pool thread -> a specific JS runtime (mutex + uv_async_send);
// returns false once the runtime is shutting down, the callback is then dropped
bool TjsRuntimeWrap::postRunnable(fn);

// off-thread completion of an RPC (blocks the caller until the host loop ran it)
pxprpc_rtbridge_host::resolveTS(ret, ...args);
pxprpc_rtbridge_host::rejectTS(ret, reason);

// background thread with automatic join
pxprpc_rtbridge_host::runInNewThread(fn);
// pool work, never block the pool
pxprpc_rtbridge_host::threadPoolRun(fn);
```

### 7.3 Rules

1. **All pxprpc object calls happen on the host thread.** `io->send/receive/close`,
   `server->*`, `pipe_connect` are not thread safe. From another thread use only
   the wrappers `pxprpc_rtbridge_bsend`, `pxprpc_rtbridge_brecv`,
   `pxprpc_rtbridge_io_close`, `pxprpc_rtbridge_pipe_connect`.
2. **`resolveTS` / `rejectTS` must not be called from the host thread** — they
   post to the host loop *and wait for it*, which self-deadlocks. On the host
   thread call `ret->resolve(...)` / `ret->reject(...)` directly.
3. They are **synchronous**: the result is copied into the RPC response inside
   `ret->resolve()`, so a stack buffer may be freed right after `resolveTS`
   returns (see the digest helpers in `mbedtls4rpc.hpp`).
4. **JS values only exist on their JS thread.** `JS_DupValue` / `JS_Call` from
   another thread is undefined behaviour; hop with `TjsRuntimeWrap::postRunnable`.
5. The JS runtime owner must not hold a JS value across a `postRunnable` boundary
   unless it was duplicated first (`JS_DupValue`) and freed on the JS thread.
6. `TJS_Stop()` is the only TJS API safe to call from the host thread; it just
   wakes the loop. Create, run, and free a runtime on the same thread.
7. Never `postRunnable` into a runtime after `TJS_FreeRuntime` — the uv loop is
   gone. `TjsRuntimeWrap::jobsClosed` + setting `rt = nullptr` **before**
   `TJS_FreeRuntime` (under `rtMutex`) closes that window.
8. `refCount` is shared between the host thread and the JS thread → it is
   `std::atomic`; never read a member of `TjsRuntimeWrap` after `freeRef()`
   (it may delete the object).
9. An RPC-held `pxprpc::PxpObject*` can be freed by the peer at any moment. If a
   job captured it and is queued to another thread, take your own `addRef()`
   first and `freeRef()` at the end of the job.
10. `runInNewThread` must eventually return; the caller owns a thread handle that
    the helper joins through the pool. Long-lived loops are fine, but there is no
    cancellation — drive them with a stop flag/handle (TJS uses `TJS_Stop`).

---

## 8. The JS bridge (`__pxprpc4tjs__`)

`pxprpc_txikijs::init()` registers two RPC functions used by JS:

| RPC | Meaning |
| --- | --- |
| `pxprpc_txikijs.NewRuntime` | create an extra TJS runtime, resolves to an opaque object handle |
| `pxprpc_txikijs.RunJs` | `eval` a string on that runtime; **rejects with the JS error message** on failure |
| `pxprpc_txikijs.SetStartupDir` | process-global startup dir for module resolution |

On top of that, `bindRpcBridge()` installs a native object on the JS global as
`globalThis.__pxprpc4tjs__` with these methods:

```ts
pipeConnect(name: string): bigint      // open a named pipe io, 0n on failure
ioSend(io: bigint, data: ArrayBuffer): void
ioReceive(io: bigint, cb: (dataOrError: ArrayBuffer | string) => void): void
ioReceiveBlock(io: bigint): ArrayBuffer | string   // synchronous, blocks the JS thread
ioClose(io: bigint): void
accessMemory(base: bigint, len: number): ArrayBuffer
freeObjStore(index: number): void      // release a native handle from a FinalizationRegistry
```

Handle discipline:

* Native objects handed to JS are `int32` indexes into
  `TjsRuntimeWrap::objStore`. Every stored object derives from
  `PxpStoreObject`, which carries a `Kind` tag, and every lookup goes through

  ```cpp
  template<typename T> T *objStoreAt(TjsRuntimeWrap *, int32_t index, PxpStoreObject::Kind);
  ```

  which validates *range*, *empty slot* and *type* before the cast. Doing a naked
  `static_cast<T*>(wrap->objStore[i])` is a crash waiting for a stale index.
* The JS side keeps the index inside a small wrapper and calls `freeObjStore()`
  from a `FinalizationRegistry` (`tjsenv.ts`). Set the stored index to `-1` after
  an explicit `close()` so that the finalizer never frees a reused slot.
* `objStore` indexes are **reused** (`freeObjStore` vector), so an index is only
  meaningful together with its generation/owner. Treat them as handles, not ids.

Two more entries live on the same object. Both are single dispatchers whose
first argument is an op code, and op 0 returns the size of the op table (a
capability probe the tests assert on).

`embedtlsSslFunc2026(op, ...)` — TLS as a memory to memory record pump, which is
how `fetch`/WebSocket shims use it on txiki.js:

| op | meaning |
| --- | --- |
| 0 | api size |
| 1 | `newSslClient(hostname)` → handle |
| 2 | `readCipherSendBuffer(handle, Uint8Array)` → bytes to send to the peer |
| 3 | `writeCipherRecvBuffer(handle, Uint8Array)` → bytes received from the peer |
| 4 | `writePlain(handle, Uint8Array)` → bytes accepted, 0 = needs more records |
| 5 | `readPlain(handle, Uint8Array)` → bytes read, 0 = needs more records |
| 6 | `newSslServer(certPem, keyPem)` → handle |
| 7 | `readCipherToClient`, 8 `writeCipherFromClient` |
| 9 | `writePlain`, 10 `readPlain`, 11 `handshakeStep` (server side) |

`widccjitFunc2026(op, ...)` — in-process C compilation (widcc):

| op | meaning |
| --- | --- |
| 0 | api size |
| 1 `newRuntime()`, 2 `deleteRuntime(rt)` |
| 3 `addHostFunction`, 4 `addHostVariable` |
| 5 `lookup(rt, name)`, 6 `listSymbols(rt)`, 7 `setIncludePaths(rt, paths)` |
| 8 `loadCode(rt, name, source)`, 9 `loadCodeFile(rt, path)`, 10 `unloadCode(mod)` |
| 11 `symbolAddress(sym)` |
| 12 `callFunction(sym, argTypes, args, resultTypes)` |
| 13 `readMemory(address, len)`, 14 `writeMemory(address, data)` |

`callFunction` takes single character type codes and returns one slot per result
type (`v` yields `[undefined]`). Invalid handles throw `TypeError` through the
`objStore` kind check; compile/call failures come back as plain `Error` values.

---

## 9. Pitfalls & gotchas

1. **Header-defined globals.** `pxprpc-txikijs/{init,widccjit,mbedtls}.hpp` define
   non-`inline` globals (`int inited`, the function-pointer tables). This only
   links because every module lands in one TU. Adding a second TU that includes
   them produces duplicate symbols — make such variables `inline`/`static`
   before that happens.
2. **`nargs` in `JSCFunctionListEntry`.** For `JS_CFUNC_generic` functions
   QuickJS pads `argv` with `undefined` up to `length` **only**. A dispatcher
   declared with `nargs = 1` that reads `argv[2]` reads out of bounds when JS
   passes fewer arguments. Keep `nargs` at the maximum argument index + 1.
3. **Unchecked `JS_ToInt32`.** On failure the output variable is untouched; with
   an uninitialized local that means "random index" and out-of-bounds access on
   the next line. Always check the return value; `JS_GetUint8Array` /
   `JS_GetArrayBuffer` / `JS_ToCString` return `nullptr` (with an exception
   already set) — return `JS_EXCEPTION` instead of dereferencing.
   **The exception must be replaced, not ignored:** returning
   `JS_NewPlainError(...)` after `JS_GetUint8Array` failed leaves the pending
   `TypeError` in the context, and every later `eval`/`import` in that runtime
   fails with that stale error. Use `JS_ThrowTypeError(...)` (or free the
   exception first). `widccjitFunc2026` op 13/14 had exactly this bug.
4. **Returning `JS_EXCEPTION` without throwing** produces an empty exception;
   use `JS_ThrowTypeError`/`JS_NewPlainError` so the JS side gets a real message.
5. **`uv_async_send` after `uv_close`/`TJS_FreeRuntime`** dereferences a freed uv
   loop. Guard with a `closed` flag *and* send the wakeup while holding the same
   mutex that sets the flag.
6. **Cross-thread `close()` on a pipe io** races with the host loop
   (`pxprpc_pipe` mutates the connection state directly, without
   `post_executable`). Post `pxprpc_rtbridge_io_close` to the host thread.
7. **`ioReceiveBlock`/`accessMemory` are raw and synchronous.** They block the JS
   thread, bypass the queue, and expose arbitrary memory. They are currently
   unused by `tjsenv.ts`; prefer the async `ioReceive`.
8. **`pxseedloader` deliberately leaks its first TJS runtime.** `tjsstart()` is
   documented as "call once per process"; the `TjsRuntimeWrap` is never freed.
   Extra runtimes must be created via `pxprpc_txikijs.NewRuntime`, which is
   refcounted and can be shut down.
9. **`TJS_SetTjsStartupDir` is process-global** and reallocates a global string.
   Set it before creating runtimes, never concurrently, and be aware that it
   affects every runtime in the process.
10. **mbedtls output sizes.** `mbedtls_sha256` → 32, `mbedtls_sha512(is384=0)` →
    64, `is384=1` → 48. A `uint8_t buf[32]` passed to `mbedtls_sha512` is a
    32-byte stack overflow.
11. **`mbedtls4rpc.hpp` runs on the uv thread pool** (4 threads). The shared
    `SslClient`/`SslServer` objects and their cipher FIFOs are not lock-protected:
    do not issue concurrent RPCs against the same handle.
12. **`launcher.exe` data directory.** The `res -> data` copy happens only when
    `data/pxseedloader-flags.txt` is absent. After changing anything under
    `res/`, delete that file (or the whole `data/`), otherwise the old assets are
    used.
13. **Windows paths in JS.** `pxseedLoaderDataDir` is built with `pathPartSep`,
    detected from `uv_exepath()`, so it contains backslashes on Windows. Never
    paste such a path into JS source by hand (a backtick or `${` breaks a
    `String.raw` tag); `jsStringLiteral()` in `pxprpc-pxseedloader/init.hpp`
    produces the escaped `"..."` literal used by the import snippet.
14. **The current desktop toolchain is 32-bit MinGW** (`MINGW-x86_32`). Never
    truncate a pointer through `int32_t`; `size_t`/`intptr_t` are 32-bit there.
15. **`processTag` matters on Android.** Activity and service are separate
    processes sharing one data directory; stdout/stderr and any generated file
    must be per-tag.
16. **RPC output types are not validated.** `para->nextObject()` returns a plain
    `pxprpc::PxpObject*`; a client that passes the wrong object type gets a
    bad `static_cast`. Validate before use when the object comes from an
    untrusted peer (a nil pointer is detected, a wrong kind is not).
17. **Object references are server-side ref-pool indexes.** They come from the
    client as plain `int32` and must be bounds checked:
    `pxprpc_server_get_ref()` now returns `NULL` outside the pool and
    `dereference()` / `freeRef()` / `_pxprpc__stepCall1` / `_pxprpc__stepPoll1`
    handle that. Before this guard, `RunJs(987654, ...)` read past the pool and
    crashed the process.

---

## 10. Debugging & verification recipes

* **Compile a module without a full build.** All modules live in one TU, so
  this validates the whole module layer:

  ```
  cd launcher/build/<toolchain>/build-pxprpc_rtbridge
  g++ @CMakeFiles/pxprpc_rtbridge.dir/includes_CXX.rsp -std=gnu++17 \
      -c ../../../deps/PxpRpc/runtime_bridge/src/pxprpc_rtbridge_host.cpp -o /tmp/t.o
  ```

  (or read the exact command from `compile_commands.json`, which the launcher
  CMakeLists enables).
* **Paths and platform flags.** First RPC to call when JS reports wrong paths:
  `pxprpc_PxseedLoader.getLoaderInfo` → `pxseedLoaderDataDir`, `processTag`,
  `hostFlags`.
* **Android logs.** stdout/stderr are redirected to
  `<data>/stdout_<processTag>.txt` and `<data>/stderr_<processTag>.txt`; TJS
  startup progress and JS import errors are written there.
* **JS runtime failures.** `pxprpc_txikijs.RunJs` rejects with the JS error
  message. On the loader side the `import(...).catch(...)` handler prints
  `[txikijs]:failed to import <path>: <err>`; `tjsrun` then exits 1, while the
  `boot0.js` path only prints and keeps waiting in
  `waitForPxseedLoaderExit()`.
* **Hangs after a worker is created.** Check that the new runtime actually
  imported its entry script: a worker that fails to connect leaves the host
  waiting on `childConnected` (see `PRtbWorkerThread` in `tjsenv.ts`).
* **Crash with a corrupt stack in a handler.** Run the suite under `gdb` with a
  command file (`set args --data ... js/run-all.js`, `run`, `bt`). A fault in
  `Parameter::nextObject()` means a client sent an object index outside the ref
  pool (see pitfall 17).
* **Run the unit tests** instead of a manual boot after touching the bindings:
  `tjsrun --data ../<toolchain>_release/data js/run-all.js` (section 11). For a
  handle/thread churn check use `js/stress.js` (section 11.3).

---

## 11. Test runner & unit tests

`launcher/tests/` contains a standalone JS test runner, built by the same CMake
project as `launcher` (target `tjsrun`, output in the build dir next to
`launcher.exe`).

### 11.1 `tjsrun`

`launcher/tests/tjsrun.c` is a clone of `launcher.c`'s bootstrap, except that the
entry module comes from the command line:

```
tjsrun [--data <data-dir>] [-n|--no-wait] <js-file>
```

* Same steps as the launcher: `chdir` to the exe dir, create `./data`, copy
  `./res` on first run (gated by `data/pxseedloader-flags.txt`), `dlopen`
  `libpxprpc_rtbridge`, `pxprpc_rtbridge_host_ensureInited()`.
* `--data DIR` uses `DIR` instead of `<exe-dir>/data` (the `res` copy is
  skipped) and, on Windows, also points the DLL search path at `DIR/..`. That
  lets the runner live in `launcher/build/<toolchain>/` while the assets and
  DLLs stay in `<toolchain>_release/`.
* The script path is resolved **before** the `chdir`, i.e. relative to the
  caller's cwd.
* Exit code: 0 when the script started, 1 when the environment or the script
  failed to start (`xplat_tjsloader_get_last_start_result()`).

Loader entry points (`extern "C"`, exported by `libpxprpc_rtbridge`):

| Export | Meaning |
| --- | --- |
| `xplat_tjsloader_start_once(wait)` | start the production entry, `data/boot0.js` |
| `xplat_tjsloader_start_script_file(path, wait)` | start an arbitrary JS file, exit 1 if it fails to import |
| `xplat_tjsloader_set_data_dir(dir)` | override the data dir (call after `ensureInited`, before starting) |
| `xplat_tjsloader_get_last_start_result()` | 0 = started, 1 = runtime/start failure |

All of them go through
`pxprpc_PxseedLoader::tjsstartWithScript(path, exitOnImportError)`.

### 11.2 JS suite

`launcher/tests/js/` is copied to `<build-dir>/js` on every build (target
`tjsrun_js`), so the suite runs as:

```
cd launcher/build/<toolchain>
tjsrun --data ../<toolchain>_release/data js/run-all.js
```

or, when `tjsrun.exe` and `js/` sit next to `data/`:

```
tjsrun js/run-all.js
```

* `run-all.js` imports every `*.test.js`, prints one line per case and finishes
  with `tjs.exit(1)` if any case failed (0 on success, 3 on the 120 s watchdog).
* `testlib.js` provides `t.test(name, fn)` plus
  `ok / eq / notEq / eqBytes / throws`, and `unwrap()` for the native helpers
  that *return* an `Error` instead of throwing. An assertion throws, so only its
  own case fails.
* `rtb-client.js` — the pxprpc client for the runtime bridge pipe
  (`RtbClient`, `PxpWriter`, `int32Of`), shared by `worker.test.js` and
  `stress.js`.
* `tls-helper.js` — `loadIdentity()` (`fixtures/tls-server.{crt,key}`) and
  `tlsRoundTrip()`, which drives one handshake plus a payload in each direction
  and returns both plaintexts.
* `basics.test.js` — ES environment and the `tjs` global (BigInt,
  SharedArrayBuffer, TextEncoder/TextDecoder, structuredClone, ESM import,
  timers).
* `pxprpc4tjs.test.js` — the `__pxprpc4tjs__` contract: every entry exists, a
  foreign or unbound receiver throws `TypeError`, `pipeConnect` returns `0n` for
  an unknown pipe, `ioSend` rejects non-`ArrayBuffer` payloads,
  `ioSend`/`ioReceiveBlock` with `0n` return `"Invalid io."` instead of
  crashing, `ioClose(0n)` and `freeObjStore(<out of range>)` are no-ops,
  `accessMemory` rejects a null range.
* `bootassets.test.js` — the startup dir
  (`globalThis[Symbol.for('tjs.internal.core')].__startupdir`) is the loader's
  data dir and holds `tjs-initialize/all.js`, `boot0.js`,
  `pxseed/www/txikirun.js`, `pxseed/www/require.js`.
* `tcpserver.test.js` — one port of the `2048 + 2048*n` sequence accepts a TCP
  connection (the pxprpc server started by `initPxseedEnviron()`). The exact
  port depends on other processes on the machine, so the port itself is not
  asserted.
* `tls.test.js` — the mbedtls binding is used as a memory to memory record pump:
  a client and a server are created from `fixtures/tls-server.{crt,key}`, the
  handshake records are exchanged through the `readCipherSendBuffer` /
  `writeCipherRecvBuffer` ops, and application data is checked in both
  directions. Also covers the client/server kind check, a broken certificate and
  freed handles.
* `widccjit.test.js` — compiles C in process (`loadCode`), resolves symbols
  (`lookup`, `listSymbols`, `symbolAddress`), calls them through the C ABI
  (`callFunction` with `i`/`l`/`v` signatures), checks that a module global
  persists between calls, exercises `readMemory` and the argument validation of
  both memory helpers.
* `worker.test.js` — worker communication: connects to
  `/pxprpc/runtime_bridge/0` with `pipeConnect`, speaks the pxprpc frame format
  directly (u32 session, i32 callable, `getFunc` = -1, `freeRef` = -2), then
  calls `pxprpc_txikijs.NewRuntime` and `pxprpc_txikijs.RunJs` to run JS in a
  second runtime on its own thread. It verifies that state persists in the
  worker, that it is not shared with the caller runtime, that a JS exception is
  reported as a rejected call, and that a freed/invalid runtime handle is
  rejected.
* `fixtures/` — small modules imported by the tests, plus the throw-away
  self-signed TLS identity.

The suite is host-free: it runs in the standalone process, where no Java pipe
server exists.

### 11.3 Stress run

`stress.js` is a separate entry point. It keeps one process alive and loops over
the paths that allocate native handles and threads, which is what exposes reuse
and teardown bugs that a single pass never reaches:

```
cd launcher/build/<toolchain>
tjsrun --data ../<toolchain>_release/data js/stress.js
```

| Rounds | What it churns |
| --- | --- |
| `TLS_ROUNDS = 20` | 20 handshakes, each with a fresh client+server pair, freed afterwards |
| `WIDCC_ROUNDS = 30` | 30 × `newRuntime` → `loadCode` → `lookup` → `callFunction` → `unloadCode` → `deleteRuntime` |
| `WORKER_CONNECTIONS × WORKER_RUNTIMES = 2 × 10` | 20 × `NewRuntime` → `RunJs` → `freeRef` on two pipes, re-checking that a freed handle is refused |

The counts are constants at the top of the file. It reuses the same helpers as
the unit tests, prints one line per round group and exits non-zero on the first
failed round (3 on a 300 s watchdog). Expect roughly two seconds.

This run is the regression check for the two bugs the suite found: the pending
`TypeError` left by `widccjitFunc2026` op 13/14 (pitfall 3) and the unchecked
ref-pool index in `pxprpc_server_get_ref` (pitfall 17).

### 11.4 txiki.js runtime tests

`deps/txiki.js/tests/js/` covers the engine itself (the `tjs` global installed by
`tjs-initialize`), not the loader. Same harness, same runner:

```
cd launcher/build/<toolchain>
tjsrun --data ../<toolchain>_release/data \
       ../../../deps/txiki.js/tests/js/run-all.js
```

| File | Coverage |
| --- | --- |
| `engine.test.js` | version/platform/pid, `engine.versions`, `compile` (bytes + module name) + `evalBytecode`, `serialize`/`deserialize` (values only, closures are rejected), base64 and UTF-8 helpers, `gc`, `isArrayBuffer`/`detachArrayBuffer`, `randomUUID` |
| `fs.test.js` | `makeDir` (recursive), `open`/`write`/`close`, `readFile`, `stat` (`isFile`, `size`), `readDir` (async iterator), `rename`, `copyFile`, `realPath`, `remove` (recursive, swallows `ENOENT`), append mode, `ENOENT` error codes, `statFs` fields |
| `tcp.test.js` | loopback `listen`/`connect`/`accept` with data in both directions, `localAddress`/`remoteAddress`, the `asyncIterator` form, `ECONNREFUSED` on a closed port, `close()` rejecting a pending `accept()` |
| `timers.test.js` | delay ordering, `clearTimeout`, microtask before timer, `setInterval`/`clearInterval`, `performance.now` monotonic |
| `safety.test.js` | the native argument checks that used to crash: `mbedtls_sha1(non-buffer)`, `__tjs_ws_fastXor(<empty mask>, buf)`, `base64ToBuffer(string)`, `spawn(..., {env: {K: Symbol()}})` must throw or return false, never fault |

32 cases. Note `readFile` returns a `Uint8Array`, `bufferToBase64` /
`base64ToBuffer` both speak bytes (the encoded form is ASCII in a `Uint8Array`),
and `compile` needs `(sourceBytes, moduleName)` and returns a module value.

The engine has no `Worker`: `src/worker.c`, `polyfills/worker.js`,
`worker/worker-bootstrap.js` and `core.__worker_bootstrap` were removed, and
`TJS_NewRuntimeInternal` lost its `is_worker` argument (the runtime is single-VM;
`core.isWorker` is hardcoded `false`). Extra runtimes are created only by
pxseedloader over the runtime bridge (`pxprpc_txikijs.NewRuntime`). The
compression polyfill detects the missing global and falls back to its
synchronous path, which `engine.test.js` pins down.

An existing `data/` directory still contains the old `polyfills/index.js`, which
imports the deleted `polyfills/worker.js`, so it has to be refreshed (section 5)
after pulling this change; otherwise the boot installs a broken `Worker` global.

A follow up audit of `deps/txiki.js/src` fixed five memory-safety defects:
`tjs__mbedtls_sha1` used the result of `JS_GetUint8Array` without a null check
(and hashed with an uninitialized length); `tjs_ws_fastXor` divided by a zero
length mask (`i1 % maskLen`, hard crash); `tjs_base64ToBuffer` had no null check
and an uninitialized `inlen`; both base64 encoder/decoder wrote into an
unchecked `js_malloc`; and `mod_process.c` passed `strlen()` the possibly null
result of `JS_ToCString()` for an `env` value (a Symbol value crashed the
process). All four are now guarded, and `safety.test.js` covers the three
JS-reachable ones.

---

## 12. Known limitations / TODO

* `mbedtls4rpc.hpp` RPC names are mangled C++ type names
  (`...ssl.newpxprpc_txikijs::__embedtlsBinding::SslClient`) — should be
  `newSslClient`; the file is still WIP and unused by the JS side.
* `pxprpc_txikijs.NewRuntime` declares `argc`/`argv` parameters that are parsed
  and then ignored.
* `pxprpc_txikijs.SetStartupDir` mutates process-global TJS state (see 9.9).
* `accessMemory` / `ioReceiveBlock` have no callers; either wire them up with
  documented constraints or delete them.
* `tjsenv.ts` does not `await` `RunJs`, so a failed worker entry surfaces as an
  unhandled rejection instead of a diagnosed error.
* The JS suite drives the loader RPCs by speaking the pxprpc frame format by
  hand (`worker.test.js`), so only the functions the tests use are covered:
  `pxprpc_txikijs.NewRuntime` / `RunJs`, plus `getFunc` / `freeRef`. The
  `pxprpc_PxseedLoader.*` RPCs, `SetStartupDir` and the `mbedtls4rpc` functions
  are still only exercised through the Java/Android host.
