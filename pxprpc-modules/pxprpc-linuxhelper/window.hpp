#pragma once
#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

#include <string>
#include <vector>

#include "codec.hpp"
#include "x11.hpp"

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;

    //Win32 SetWindowPos flags kept so callers can reuse one code path.
    const int32_t SWP_NOSIZE = 0x0001;
    const int32_t SWP_NOMOVE = 0x0002;
    const int32_t SWP_NOZORDER = 0x0004;
    const int32_t SWP_NOACTIVATE = 0x0010;
    const int32_t SWP_SHOWWINDOW = 0x0040;
    const int32_t SWP_HIDEWINDOW = 0x0080;

    const int64_t HWND_TOP = 0;
    const int64_t HWND_BOTTOM = 1;
    const int64_t HWND_TOPMOST = -1;
    const int64_t HWND_NOTOPMOST = -2;

    pxprpc::Serializer *X11SerializeRect(const X11Rect &rect){
        auto ser = new pxprpc::Serializer();
        ser->prepareSerializing(32);
        ser->putInt(rect.left);
        ser->putInt(rect.top);
        ser->putInt(rect.right);
        ser->putInt(rect.bottom);
        return ser;
    }

    void X11SetWindowState(Display *dpy, Window win, bool add, const char *stateAtom){
        X11SendEventToWindow(dpy, win, "_NET_WM_STATE", add ? 1 : 0,
            (long)X11Atom(dpy, stateAtom), 0, 1, 0);
    }

    //Moves the frame rectangle (outer geometry), like Win32 MoveWindow.
    bool X11SetFrameRect(Display *dpy, Window win, int x, int y, int width, int height,
        bool hasX, bool hasY, bool hasWidth, bool hasHeight, std::string &error){
        X11Rect current;
        if (!X11WindowFrameRect(dpy, win, &current)) {
            error = "Cannot query window geometry";
            return false;
        }
        int frameX = hasX ? x : current.left;
        int frameY = hasY ? y : current.top;
        int frameWidth = hasWidth ? width : current.right - current.left;
        int frameHeight = hasHeight ? height : current.bottom - current.top;
        if (frameWidth <= 0 || frameHeight <= 0) {
            error = "Invalid window size";
            return false;
        }
        //A reparenting window manager owns the frame, so the request goes
        //through EWMH with NorthWestGravity (x/y is the frame corner).
        if (X11TopLevelAncestor(dpy, win) != win) {
            long flags = 0;
            if (hasX) flags |= 1;
            if (hasY) flags |= 2;
            if (hasWidth) flags |= 4;
            if (hasHeight) flags |= 8;
            const long northWestGravity = 1;
            X11SendEventToWindow(dpy, win, "_NET_MOVERESIZE_WINDOW",
                northWestGravity | (flags << 8), frameX, frameY, frameWidth, frameHeight);
            return true;
        }
        X11Rect extents;
        X11FrameExtents(dpy, win, &extents);
        X11ErrorTrap trap(dpy);
        XMoveResizeWindow(dpy, win, frameX + extents.left, frameY + extents.top,
            (unsigned int)(frameWidth - extents.left - extents.right),
            (unsigned int)(frameHeight - extents.top - extents.bottom));
        int code = trap.finish();
        if (code != 0) {
            error = X11ErrorString(dpy, code);
            return false;
        }
        return true;
    }

    void enumWindowsRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        auto result = new pxprpc::TableSerializer();
        result->setColumnsInfo("lsiiii", {"handle", "title", "left", "top", "right", "bottom"});
        for (auto win : X11ClientList(dpy, DefaultRootWindow(dpy))) {
            X11Rect rect;
            if (!X11WindowFrameRect(dpy, win, &rect)) {
                continue;
            }
            result->addValue((int64_t)win);
            result->addValue(X11WindowName(dpy, win));
            result->addValue((int32_t)rect.left);
            result->addValue((int32_t)rect.top);
            result->addValue((int32_t)rect.right);
            result->addValue((int32_t)rect.bottom);
        }
        ret->resolve(result->buildSer());
        delete result;
    }

    void getForegroundWindowRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        ret->resolve((int64_t)X11ActiveWindow(dpy));
    }

    void getWindowTextRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        ret->resolve(X11WindowName(dpy, (Window)para->nextLong()));
    }

    void setWindowTextRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        std::string text = para->nextString();
        X11ErrorTrap trap(dpy);
        XStoreName(dpy, win, text.c_str());
        XChangeProperty(dpy, win, X11Atom(dpy, "_NET_WM_NAME"), X11Atom(dpy, "UTF8_STRING"), 8,
            PropModeReplace, reinterpret_cast<const unsigned char *>(text.data()), (int)text.size());
        XFlush(dpy);
        int code = trap.finish();
        if (code != 0) {
            ret->reject(X11ErrorString(dpy, code));
            return;
        }
        ret->resolve();
    }

    void getClassNameRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        ret->resolve(X11WindowClass(dpy, (Window)para->nextLong()));
    }

    void findWindowRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        std::string className = para->nextString();
        std::string windowTitle = para->nextString();
        Window found = 0;
        for (auto win : X11ClientList(dpy, DefaultRootWindow(dpy))) {
            if (!className.empty() && X11WindowClass(dpy, win) != className) {
                continue;
            }
            if (!windowTitle.empty() && X11WindowName(dpy, win) != windowTitle) {
                continue;
            }
            found = win;
            break;
        }
        ret->resolve((int64_t)found);
    }

    void setWindowPosRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        int64_t insertAfter = para->nextLong();
        int32_t x = para->nextInt();
        int32_t y = para->nextInt();
        int32_t width = para->nextInt();
        int32_t height = para->nextInt();
        int32_t flags = para->nextInt();
        if ((flags & SWP_HIDEWINDOW) != 0) {
            XUnmapWindow(dpy, win);
        }
        std::string error;
        bool hasSize = (flags & SWP_NOSIZE) == 0;
        bool hasMove = (flags & SWP_NOMOVE) == 0;
        if ((hasSize || hasMove) &&
            !X11SetFrameRect(dpy, win, x, y, width, height, hasMove, hasMove, hasSize, hasSize, error)) {
            ret->reject(error);
            return;
        }
        if ((flags & SWP_NOZORDER) == 0) {
            if (insertAfter == HWND_TOPMOST) {
                X11SetWindowState(dpy, win, true, "_NET_WM_STATE_ABOVE");
            } else if (insertAfter == HWND_NOTOPMOST) {
                X11SetWindowState(dpy, win, false, "_NET_WM_STATE_ABOVE");
            } else if (insertAfter == HWND_BOTTOM) {
                XLowerWindow(dpy, win);
            } else if (insertAfter == HWND_TOP) {
                XRaiseWindow(dpy, win);
            }
        }
        if ((flags & SWP_SHOWWINDOW) != 0) {
            XMapWindow(dpy, win);
        }
        XFlush(dpy);
        ret->resolve();
    }

    void moveWindowRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        int32_t x = para->nextInt();
        int32_t y = para->nextInt();
        int32_t width = para->nextInt();
        int32_t height = para->nextInt();
        para->nextInt();
        std::string error;
        if (!X11SetFrameRect(dpy, win, x, y, width, height, true, true, true, true, error)) {
            ret->reject(error);
            return;
        }
        XFlush(dpy);
        ret->resolve();
    }

    //cmd uses the SW_* values; returns the previous visibility like Win32.
    void showWindowRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        int32_t cmd = para->nextInt();
        XWindowAttributes attrs;
        if (!XGetWindowAttributes(dpy, win, &attrs)) {
            ret->reject("Invalid window");
            return;
        }
        int32_t previous = attrs.map_state == IsViewable ? 1 : 0;
        switch (cmd) {
            case 0: //SW_HIDE
                XUnmapWindow(dpy, win);
                break;
            case 2: //SW_SHOWMINIMIZED
            case 6: //SW_MINIMIZE
            case 7: //SW_SHOWMINNOACTIVE
                XIconifyWindow(dpy, win, DefaultScreen(dpy));
                break;
            case 3: //SW_SHOWMAXIMIZED
                X11SetWindowState(dpy, win, true, "_NET_WM_STATE_MAXIMIZED_VERT");
                X11SetWindowState(dpy, win, true, "_NET_WM_STATE_MAXIMIZED_HORZ");
                XMapWindow(dpy, win);
                break;
            case 9: //SW_RESTORE
                X11SetWindowState(dpy, win, false, "_NET_WM_STATE_MAXIMIZED_VERT");
                X11SetWindowState(dpy, win, false, "_NET_WM_STATE_MAXIMIZED_HORZ");
                XMapWindow(dpy, win);
                X11SendEventToWindow(dpy, win, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
                break;
            case 4: //SW_SHOWNOACTIVATE
            case 8: //SW_SHOWNA
                XMapWindow(dpy, win);
                break;
            default: //SW_SHOWNORMAL, SW_SHOW, SW_SHOWDEFAULT
                XMapWindow(dpy, win);
                XRaiseWindow(dpy, win);
                X11SendEventToWindow(dpy, win, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
                break;
        }
        XFlush(dpy);
        ret->resolve(previous);
    }

    bool X11ReturnFrameRect(Display *dpy, Window win, NamedFunctionPPImpl1::AsyncReturn *ret){
        X11Rect rect;
        if (!X11WindowFrameRect(dpy, win, &rect)) {
            ret->reject("Cannot query window geometry");
            return false;
        }
        ret->resolve(X11SerializeRect(rect));
        return true;
    }

    void getWindowRectRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        X11ReturnFrameRect(dpy, (Window)para->nextLong(), ret);
    }

    //X11 has no invisible resize border, the frame rectangle is already the
    //visual bounds.
    void getWindowFrameBoundsRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        X11ReturnFrameRect(dpy, (Window)para->nextLong(), ret);
    }

    void setWindowZIndexRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        std::string position = para->nextString();
        if (position == "topmost") {
            X11SetWindowState(dpy, win, true, "_NET_WM_STATE_ABOVE");
        } else if (position == "notopmost") {
            X11SetWindowState(dpy, win, false, "_NET_WM_STATE_ABOVE");
        } else if (position == "top") {
            XRaiseWindow(dpy, win);
            X11SendEventToWindow(dpy, win, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
        } else if (position == "bottom") {
            X11SetWindowState(dpy, win, true, "_NET_WM_STATE_BELOW");
            XLowerWindow(dpy, win);
        } else {
            ret->reject("Unknown position: " + position);
            return;
        }
        XFlush(dpy);
        ret->resolve();
    }

    //Only whole window alpha is available (compositor property); the color key
    //of LWA_COLORKEY has no X11 counterpart and is ignored.
    void setLayeredWindowAttributesRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window win = (Window)para->nextLong();
        para->nextInt();
        int32_t alpha = para->nextInt();
        int32_t flags = para->nextInt();
        const int32_t LWA_ALPHA = 0x00000002;
        if ((flags & LWA_ALPHA) == 0) {
            XDeleteProperty(dpy, win, X11Atom(dpy, "_NET_WM_WINDOW_OPACITY"));
            XFlush(dpy);
            ret->resolve();
            return;
        }
        if (alpha < 0) {
            alpha = 0;
        }
        if (alpha > 255) {
            alpha = 255;
        }
        long opacity = (long)alpha * 0x01010101L;
        XChangeProperty(dpy, win, X11Atom(dpy, "_NET_WM_WINDOW_OPACITY"), XA_CARDINAL, 32,
            PropModeReplace, reinterpret_cast<unsigned char *>(&opacity), 1);
        XFlush(dpy);
        ret->resolve();
    }

    //Named for parity with the Win32 helper, but X11 reports the process id
    //(_NET_WM_PID), there is no per window thread.
    void getWindowThreadProcessIdRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        ret->resolve(X11WindowPid(dpy, (Window)para->nextLong()));
    }

    void getWindowProcessPathRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        int64_t pid = X11WindowPid(dpy, (Window)para->nextLong());
        if (pid <= 0) {
            ret->resolve(std::string(""));
            return;
        }
        std::string linkPath = "/proc/" + std::to_string(pid) + "/exe";
        std::vector<char> buffer(4096, '\0');
        ssize_t got = ::readlink(linkPath.c_str(), buffer.data(), buffer.size() - 1);
        if (got <= 0) {
            ret->resolve(std::string(""));
            return;
        }
        ret->resolve(std::string(buffer.data(), (size_t)got));
    }

    void registerWindowFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.EnumWindows", enumWindowsRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetForegroundWindow", getForegroundWindowRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetWindowText", getWindowTextRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetWindowText", setWindowTextRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetClassName", getClassNameRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.FindWindow", findWindowRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetWindowPos", setWindowPosRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.MoveWindow", moveWindowRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.ShowWindow", showWindowRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetWindowRect", getWindowRectRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetWindowFrameBounds", getWindowFrameBoundsRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetWindowZIndex", setWindowZIndexRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetLayeredWindowAttributes", setLayeredWindowAttributesRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetWindowThreadProcessId", getWindowThreadProcessIdRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetWindowProcessPath", getWindowProcessPathRpc)
        );
    }
}
#endif
