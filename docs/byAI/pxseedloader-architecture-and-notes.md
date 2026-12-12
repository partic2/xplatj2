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
| `launcher/CMakeLists.txt` | Builds `launcher` plus libuv / SDL / widcc-jit / txiki.js / simpleffi / `pxprpc_rtbridge` from `deps/`. |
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
   into `./data` (`xcopy` / `cp -r -T`). If it is still missing → `return 1`.
3. `dlopen("libpxprpc_rtbridge")` → `pxprpc_rtbridge_host_ensureInited()` →
   `xplat_tjsloader_start_once(1)`.
4. `xplat_tjsloader_start_once(wait)`:
   * `pxprpc_PxseedLoader::init()` — registers RPCs, sets `processTag` = pid,
     computes `pxseedLoaderDataDir` from `uv_exepath()`, starts the TCP RPC
     server, fills `hostFlags` with the compiler/platform macros.
   * `tjsstart()` — `pxprpc_txikijs::init()`,
     `SetTjsStartupDir(pxseedLoaderDataDir)`, create a `TjsRuntimeWrap`, and on
     its JS thread import `<data>/boot0.js`.
   * optionally `waitForPxseedLoaderExit()` (semaphore).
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
ioReceive(io: bigint, cb: (err: string, data?: ArrayBuffer) => void): void
ioReceiveBlock(io: bigint): ArrayBuffer | string   // synchronous, blocks the JS thread
ioClose(io: bigint): void
accessMemory(base: bigint, len: number): SharedArrayBuffer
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
13. **Windows paths in JS.** `import()` snippets must use `String.raw\`...\``
    because `pxseedLoaderDataDir` contains backslashes; `pathPartSep` is detected
    from `uv_exepath()`.
14. **The current desktop toolchain is 32-bit MinGW** (`MINGW-x86_32`). Never
    truncate a pointer through `int32_t`; `size_t`/`intptr_t` are 32-bit there.
15. **`processTag` matters on Android.** Activity and service are separate
    processes sharing one data directory; stdout/stderr and any generated file
    must be per-tag.
16. **RPC output types are not validated.** `para->nextObject()` returns a plain
    `pxprpc::PxpObject*`; a client that passes the wrong object type gets a
    bad `static_cast`. Validate before use when the object comes from an
    untrusted peer.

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
  message; on the loader side `tjsstart()` prints `failed to import ...` and
  requests process exit instead of blocking forever in
  `waitForPxseedLoaderExit()`.
* **Hangs after a worker is created.** Check that the new runtime actually
  imported its entry script: a worker that fails to connect leaves the host
  waiting on `childConnected` (see `PRtbWorkerThread` in `tjsenv.ts`).

---

## 11. Known limitations / TODO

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
* No automated tests cover the loader; verification is manual
  (build → run → check the data dir logs).
