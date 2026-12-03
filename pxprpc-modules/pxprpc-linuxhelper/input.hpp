#pragma once
#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

extern "C" {
#include <X11/Xproto.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/record.h>
}

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "codec.hpp"
#include "event.hpp"
#include "x11.hpp"

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::rejectTS;

    //Same values the Win32 helper sends, so the RPC payload stays identical.
    const int32_t INPUT_MOUSE = 0;
    const int32_t INPUT_KEYBOARD = 1;

    //keyEvent: low 16 bits hold the X11 keycode, then ctrl/shift/alt/keyup.
    const int32_t X11_KEY_CTRL = 0x100000;
    const int32_t X11_KEY_SHIFT = 0x200000;
    const int32_t X11_KEY_ALT = 0x400000;
    const int32_t X11_KEY_UP = 0x800000;

    //Mouse "message" values carry the X event type.
    const int32_t X11_MOUSE_BUTTON_PRESS = 4;
    const int32_t X11_MOUSE_BUTTON_RELEASE = 5;
    const int32_t X11_MOUSE_MOTION = 6;

    //Win32 RegisterHotKey modifier bits, mapped onto X11 modifier masks.
    const int32_t MOD_ALT = 0x0001;
    const int32_t MOD_CONTROL = 0x0002;
    const int32_t MOD_SHIFT = 0x0004;
    const int32_t MOD_WIN = 0x0008;

    struct X11HotKeyEntry{
        int32_t id = 0;
        int32_t modifiers = 0;
        int32_t keyCode = 0;
    };

    std::vector<X11HotKeyEntry> x11HotKeys;
    std::mutex x11HotKeyLock;
    std::mutex x11RecordStartLock;
    bool x11RecordStarted = false;
    std::string x11RecordStartError;
    uv_sem_t x11RecordReadySem;

    bool EventSourcesHavePending(std::set<pxprpc::EventDispatcher *> &sources){
        EventSourcesGuard guard;
        for (auto dispatcher : sources) {
            if (dispatcher->pendingReturn != nullptr) {
                return true;
            }
        }
        return false;
    }

    bool X11HotKeyMatches(int32_t modifiers, uint32_t state){
        bool wantCtrl = (modifiers & MOD_CONTROL) != 0;
        bool wantShift = (modifiers & MOD_SHIFT) != 0;
        bool wantAlt = (modifiers & MOD_ALT) != 0;
        bool wantWin = (modifiers & MOD_WIN) != 0;
        if (wantCtrl != ((state & ControlMask) != 0)) {
            return false;
        }
        if (wantShift != ((state & ShiftMask) != 0)) {
            return false;
        }
        if (wantAlt != ((state & Mod1Mask) != 0)) {
            return false;
        }
        if (wantWin != ((state & Mod4Mask) != 0)) {
            return false;
        }
        return true;
    }

    void X11EmitHotKeys(int32_t keyCode, uint32_t state){
        std::vector<int32_t> ids;
        {
            std::lock_guard<std::mutex> guard(x11HotKeyLock);
            for (auto &entry : x11HotKeys) {
                if (entry.keyCode == keyCode && X11HotKeyMatches(entry.modifiers, state)) {
                    ids.push_back(entry.id);
                }
            }
        }
        for (auto id : ids) {
            pxprpc_rtbridge_host::postRunnable([id]()->void {
                emitEvent(hotkeySources, [id](pxprpc::Serializer *ser)->void {
                    ser->putInt(id);
                });
            });
        }
    }

    //XRecord delivers the 32 byte wire event, xEvent from Xproto.h has exactly
    //that layout in the client byte order.
    void X11RecordCallback(XPointer, XRecordInterceptData *data){
        if (data->category == XRecordFromServer) {
            auto event = reinterpret_cast<xEvent *>(data->data);
            int type = event->u.u.type;
            if (type == KeyPress || type == KeyRelease) {
                int32_t keyCode = (int32_t)event->u.u.detail;
                uint32_t state = (uint32_t)event->u.keyButtonPointer.state;
                bool keyUp = type == KeyRelease;
                bool anyKeyboard = EventSourcesHavePending(keyboardHookSources);
                bool anyHotKey = false;
                {
                    std::lock_guard<std::mutex> guard(x11HotKeyLock);
                    anyHotKey = !x11HotKeys.empty();
                }
                if (anyKeyboard) {
                    int32_t keyEvent = keyCode & 0xFFFF;
                    if ((state & ControlMask) != 0) {
                        keyEvent |= X11_KEY_CTRL;
                    }
                    if ((state & ShiftMask) != 0) {
                        keyEvent |= X11_KEY_SHIFT;
                    }
                    if ((state & Mod1Mask) != 0) {
                        keyEvent |= X11_KEY_ALT;
                    }
                    if (keyUp) {
                        keyEvent |= X11_KEY_UP;
                    }
                    pxprpc_rtbridge_host::postRunnable([keyEvent]()->void {
                        emitEvent(keyboardHookSources, [keyEvent](pxprpc::Serializer *ser)->void {
                            ser->putInt(INPUT_KEYBOARD);
                            ser->putInt(keyEvent);
                        });
                    });
                }
                if (!keyUp && anyHotKey) {
                    X11EmitHotKeys(keyCode, state);
                }
            } else if (type == ButtonPress || type == ButtonRelease) {
                if (EventSourcesHavePending(mouseHookSources)) {
                    int32_t message = type;
                    int32_t x = event->u.keyButtonPointer.rootX;
                    int32_t y = event->u.keyButtonPointer.rootY;
                    int32_t detail = (int32_t)event->u.u.detail;
                    pxprpc_rtbridge_host::postRunnable([message, x, y, detail]()->void {
                        emitEvent(mouseHookSources, [message, x, y, detail](pxprpc::Serializer *ser)->void {
                            ser->putInt(INPUT_MOUSE);
                            ser->putInt(message);
                            ser->putInt(x);
                            ser->putInt(y);
                            ser->putInt(detail);
                        });
                    });
                }
            } else if (type == MotionNotify) {
                if (EventSourcesHavePending(mouseHookSources)) {
                    int32_t message = type;
                    int32_t x = event->u.keyButtonPointer.rootX;
                    int32_t y = event->u.keyButtonPointer.rootY;
                    pxprpc_rtbridge_host::postRunnable([message, x, y]()->void {
                        emitEvent(mouseHookSources, [message, x, y](pxprpc::Serializer *ser)->void {
                            ser->putInt(INPUT_MOUSE);
                            ser->putInt(message);
                            ser->putInt(x);
                            ser->putInt(y);
                            ser->putInt(0);
                        });
                    });
                }
            }
        }
        XRecordFreeData(data);
    }

    //XRecordEnableContext blocks forever, so it needs its own thread and
    //Display connection.
    void X11RecordThreadMain(){
        Display *dpy = XOpenDisplay(nullptr);
        if (dpy == nullptr) {
            x11RecordStartError = "Cannot open X display";
            uv_sem_post(&x11RecordReadySem);
            return;
        }
        int major = 0;
        int minor = 0;
        if (!XRecordQueryVersion(dpy, &major, &minor)) {
            x11RecordStartError = "XRecord extension is not available";
            uv_sem_post(&x11RecordReadySem);
            return;
        }
        XRecordRange *range = XRecordAllocRange();
        range->device_events.first = KeyPress;
        range->device_events.last = MotionNotify;
        XRecordClientSpec clients = XRecordAllClients;
        XRecordContext context = XRecordCreateContext(dpy, 0, &clients, 1, &range, 1);
        XFree(range);
        if (context == 0) {
            x11RecordStartError = "XRecordCreateContext failed";
            uv_sem_post(&x11RecordReadySem);
            return;
        }
        XSync(dpy, False);
        x11RecordStarted = true;
        uv_sem_post(&x11RecordReadySem);
        XRecordEnableContext(dpy, context, X11RecordCallback, nullptr);
    }

    bool EnsureRecordService(std::string &error){
        std::lock_guard<std::mutex> guard(x11RecordStartLock);
        if (x11RecordStarted) {
            return true;
        }
        if (!x11RecordStartError.empty()) {
            error = x11RecordStartError;
            return false;
        }
        uv_sem_init(&x11RecordReadySem, 0);
        pxprpc_rtbridge_host::runInNewThread([]()->void {
            X11RecordThreadMain();
        });
        uv_sem_wait(&x11RecordReadySem);
        uv_sem_destroy(&x11RecordReadySem);
        if (!x11RecordStarted) {
            if (x11RecordStartError.empty()) {
                x11RecordStartError = "XRecord service failed to start";
            }
            error = x11RecordStartError;
            return false;
        }
        return true;
    }

    void createKeyboardEventListenerRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string error;
        if (!EnsureRecordService(error)) {
            ret->reject(error);
            return;
        }
        auto dispatcher = new pxprpc::EventDispatcher();
        addEventSource(keyboardHookSources, dispatcher);
        ret->resolve(static_cast<pxprpc::NamedFunctionPP *>(dispatcher));
    }

    void createMouseEventListenerRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string error;
        if (!EnsureRecordService(error)) {
            ret->reject(error);
            return;
        }
        auto dispatcher = new pxprpc::EventDispatcher();
        addEventSource(mouseHookSources, dispatcher);
        ret->resolve(static_cast<pxprpc::NamedFunctionPP *>(dispatcher));
    }

    void createHotkeyEventListenerRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string error;
        if (!EnsureRecordService(error)) {
            ret->reject(error);
            return;
        }
        auto dispatcher = new pxprpc::EventDispatcher();
        addEventSource(hotkeySources, dispatcher);
        ret->resolve(static_cast<pxprpc::NamedFunctionPP *>(dispatcher));
    }

    //vk is the X11 keycode, modifiers use the Win32 MOD_* bits.
    void registerHotKeyRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        int32_t id = para->nextInt();
        int32_t modifiers = para->nextInt();
        int32_t keyCode = para->nextInt();
        if (!X11Display()) {
            ret->reject("Cannot open X display");
            return;
        }
        std::lock_guard<std::mutex> guard(x11HotKeyLock);
        for (auto &entry : x11HotKeys) {
            if (entry.id == id) {
                entry.modifiers = modifiers;
                entry.keyCode = keyCode;
                ret->resolve();
                return;
            }
        }
        X11HotKeyEntry entry;
        entry.id = id;
        entry.modifiers = modifiers;
        entry.keyCode = keyCode;
        x11HotKeys.push_back(entry);
        ret->resolve();
    }

    void unregisterHotKeyRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        int32_t id = para->nextInt();
        std::lock_guard<std::mutex> guard(x11HotKeyLock);
        for (auto it = x11HotKeys.begin(); it != x11HotKeys.end(); it++) {
            if (it->id == id) {
                x11HotKeys.erase(it);
                ret->resolve();
                return;
            }
        }
        ret->reject("Hotkey id is not registered: " + std::to_string(id));
    }

    //keys hold X11 keycodes, the result has one 0/1 byte per keycode.
    void getKeyStateRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto rawPara = para->asRaw();
        int32_t count = rawPara->length;
        if (count <= 0) {
            ret->resolve();
            return;
        }
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        char keymap[32] = {0};
        XQueryKeymap(dpy, keymap);
        auto keys = reinterpret_cast<uint8_t *>(rawPara->base);
        auto buf = new uint8_t[count]();
        for (int32_t i = 0; i < count; i++) {
            int keyCode = keys[i];
            bool pressed = keyCode >= 0 && keyCode < 256 &&
                (keymap[keyCode / 8] & (char)(1 << (keyCode % 8))) != 0;
            buf[i] = pressed ? 1 : 0;
        }
        ret->resolve(buf, count);
        delete[] buf;
    }

    bool X11EnsureXTest(Display *dpy, std::string &error){
        int eventBase = 0;
        int errorBase = 0;
        int major = 0;
        int minor = 0;
        if (!XTestQueryExtension(dpy, &eventBase, &errorBase, &major, &minor)) {
            error = "XTEST extension is not available";
            return false;
        }
        return true;
    }

    void X11SendMouseEvent(Display *dpy, int32_t mouseFlags, int32_t dx, int32_t dy, int32_t data){
        const int32_t MOUSEEVENTF_MOVE = 0x0001;
        const int32_t MOUSEEVENTF_LEFTDOWN = 0x0002;
        const int32_t MOUSEEVENTF_LEFTUP = 0x0004;
        const int32_t MOUSEEVENTF_RIGHTDOWN = 0x0008;
        const int32_t MOUSEEVENTF_RIGHTUP = 0x0010;
        const int32_t MOUSEEVENTF_MIDDLEDOWN = 0x0020;
        const int32_t MOUSEEVENTF_MIDDLEUP = 0x0040;
        const int32_t MOUSEEVENTF_XDOWN = 0x0080;
        const int32_t MOUSEEVENTF_XUP = 0x0100;
        const int32_t MOUSEEVENTF_WHEEL = 0x0800;
        const int32_t MOUSEEVENTF_HWHEEL = 0x1000;
        if ((mouseFlags & MOUSEEVENTF_MOVE) != 0) {
            XTestFakeMotionEvent(dpy, -1, dx, dy, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_LEFTDOWN) != 0) {
            XTestFakeButtonEvent(dpy, 1, True, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_LEFTUP) != 0) {
            XTestFakeButtonEvent(dpy, 1, False, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_RIGHTDOWN) != 0) {
            XTestFakeButtonEvent(dpy, 3, True, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_RIGHTUP) != 0) {
            XTestFakeButtonEvent(dpy, 3, False, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_MIDDLEDOWN) != 0) {
            XTestFakeButtonEvent(dpy, 2, True, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_MIDDLEUP) != 0) {
            XTestFakeButtonEvent(dpy, 2, False, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_XDOWN) != 0) {
            XTestFakeButtonEvent(dpy, 8, True, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_XUP) != 0) {
            XTestFakeButtonEvent(dpy, 8, False, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_WHEEL) != 0) {
            int button = data >= 0 ? 4 : 5;
            XTestFakeButtonEvent(dpy, button, True, CurrentTime);
            XTestFakeButtonEvent(dpy, button, False, CurrentTime);
        }
        if ((mouseFlags & MOUSEEVENTF_HWHEEL) != 0) {
            int button = data >= 0 ? 7 : 6;
            XTestFakeButtonEvent(dpy, button, True, CurrentTime);
            XTestFakeButtonEvent(dpy, button, False, CurrentTime);
        }
    }

    //Wire format matches the Win32 helper: count, then per event type and
    //either (dwFlags, wVk) for keyboard or (dwFlags, dx, dy, mouseData).
    void sendInputRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        int32_t inputCount = para->nextInt();
        if (inputCount <= 0 || inputCount > 4096) {
            ret->reject("Invalid input count");
            return;
        }
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        std::string error;
        if (!X11EnsureXTest(dpy, error)) {
            ret->reject(error);
            return;
        }
        const int32_t KEYEVENTF_KEYUP = 0x0002;
        const int32_t KEYEVENTF_UNICODE = 0x0004;
        struct InputRecord{
            int32_t type;
            int32_t flags;
            int32_t vk;
            int32_t dx;
            int32_t dy;
            int32_t data;
        };
        std::vector<InputRecord> records;
        records.reserve((size_t)inputCount);
        for (int32_t i = 0; i < inputCount; i++) {
            InputRecord record = {};
            record.type = para->nextInt();
            if (record.type == INPUT_KEYBOARD) {
                record.flags = para->nextInt();
                record.vk = para->nextInt();
                if ((record.flags & KEYEVENTF_UNICODE) != 0) {
                    ret->reject("KEYEVENTF_UNICODE is not supported on X11");
                    return;
                }
            } else if (record.type == INPUT_MOUSE) {
                record.flags = para->nextInt();
                record.dx = para->nextInt();
                record.dy = para->nextInt();
                record.data = para->nextInt();
            } else {
                ret->reject("Unsupported INPUT type: " + std::to_string(record.type));
                return;
            }
            records.push_back(record);
        }
        for (auto &record : records) {
            if (record.type == INPUT_KEYBOARD) {
                bool pressed = (record.flags & KEYEVENTF_KEYUP) == 0;
                XTestFakeKeyEvent(dpy, (unsigned int)record.vk, pressed ? True : False, CurrentTime);
            } else {
                X11SendMouseEvent(dpy, record.flags, record.dx, record.dy, record.data);
            }
        }
        XFlush(dpy);
        ret->resolve();
    }

    void setCursorPosRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        int32_t x = para->nextInt();
        int32_t y = para->nextInt();
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0, x, y);
        XFlush(dpy);
        ret->resolve();
    }

    void registerInputFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.CreateKeyboardEventListener", createKeyboardEventListenerRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.CreateMouseEventListener", createMouseEventListenerRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.CreateHotkeyEventListener", createHotkeyEventListenerRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.RegisterHotKey", registerHotKeyRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.UnregisterHotKey", unregisterHotKeyRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetKeyState", getKeyStateRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SendInput", sendInputRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetCursorPos", setCursorPosRpc)
        );
    }
}
#endif
