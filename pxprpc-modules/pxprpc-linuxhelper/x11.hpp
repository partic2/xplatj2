#pragma once
#ifdef PXPRPC_LINUXHELPER_HAVE_X11

extern "C" {
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
}

#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "codec.hpp"

namespace pxprpc_linuxhelper{
    //Xlib keeps one process wide error handler, so error trapped requests must
    //be serialized as well.
    std::mutex x11GlobalLock;
    std::once_flag x11InitOnce;

    void X11GlobalInit(){
        std::call_once(x11InitOnce, []()->void {
            //Multiple module threads each open their own Display connection.
            XInitThreads();
        });
    }

    struct X11ThreadDisplay{
        Display *dpy = nullptr;
        //The connection is intentionally kept until the process exits: XCloseDisplay
        //from a thread exit handler can run after libX11's own teardown and crash.
    };

    //One display connection per thread. A Display must not be shared between
    //threads, so every thread that touches Xlib calls this.
    Display *X11Display(){
        X11GlobalInit();
        static thread_local X11ThreadDisplay holder;
        if (holder.dpy == nullptr) {
            holder.dpy = XOpenDisplay(nullptr);
        }
        return holder.dpy;
    }

    std::string X11ErrorString(Display *dpy, int code){
        char buffer[256] = {0};
        XGetErrorText(dpy, code, buffer, sizeof(buffer));
        return std::string(buffer) + " (" + std::to_string(code) + ")";
    }

    thread_local int x11ErrorCode = 0;

    int X11ErrorHandler(Display *, XErrorEvent *event){
        x11ErrorCode = event->error_code;
        return 0;
    }

    //Turns asynchronous X errors into a return value instead of the default
    //handler that terminates the process.
    class X11ErrorTrap{
        public:
        Display *dpy;
        XErrorHandler previous = nullptr;
        bool active = false;
        X11ErrorTrap(Display *dpyIn):dpy(dpyIn){
            x11GlobalLock.lock();
            x11ErrorCode = 0;
            previous = XSetErrorHandler(X11ErrorHandler);
            active = true;
        }
        int finish(){
            if (!active) {
                return x11ErrorCode;
            }
            XSync(dpy, False);
            int code = x11ErrorCode;
            XSetErrorHandler(previous);
            active = false;
            x11GlobalLock.unlock();
            return code;
        }
        ~X11ErrorTrap(){
            if (active) {
                finish();
            }
        }
    };

    Atom X11Atom(Display *dpy, const char *name){
        return XInternAtom(dpy, name, False);
    }

    struct X11Rect{
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
    };

    //Returns property bytes, empty when missing. Caller gets raw bytes because
    //UTF8_STRING and STRING are both copied verbatim.
    bool X11ReadProperty(Display *dpy, Window win, Atom property, Atom type,
        unsigned long maxLength, Atom *actualType, std::string &out){
        Atom typeOut = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        int status = XGetWindowProperty(dpy, win, property, 0, (long)maxLength, False,
            type, &typeOut, &format, &count, &after, &data);
        if (status != Success || data == nullptr) {
            if (data != nullptr) {
                XFree(data);
            }
            return false;
        }
        out.assign(reinterpret_cast<char *>(data), count);
        while (!out.empty() && out.back() == '\0') {
            out.pop_back();
        }
        XFree(data);
        if (actualType != nullptr) {
            *actualType = typeOut;
        }
        return true;
    }

    bool X11ReadCardinals(Display *dpy, Window win, const char *name, long *values, int count){
        Atom actualType = 0;
        int format = 0;
        unsigned long got = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        int status = XGetWindowProperty(dpy, win, X11Atom(dpy, name), 0, count, False,
            XA_CARDINAL, &actualType, &format, &got, &after, &data);
        if (status != Success || data == nullptr) {
            if (data != nullptr) {
                XFree(data);
            }
            return false;
        }
        bool ok = actualType == XA_CARDINAL && format == 32 && got >= (unsigned long)count;
        if (ok) {
            auto raw = reinterpret_cast<long *>(data);
            for (int i = 0; i < count; i++) {
                values[i] = raw[i];
            }
        }
        XFree(data);
        return ok;
    }

    //_NET_WM_NAME (UTF-8) with WM_NAME as fallback.
    std::string X11WindowName(Display *dpy, Window win){
        std::string result;
        Atom actualType = 0;
        if (X11ReadProperty(dpy, win, X11Atom(dpy, "_NET_WM_NAME"), X11Atom(dpy, "UTF8_STRING"),
            4096, &actualType, result) && !result.empty()) {
            return result;
        }
        result.clear();
        X11ReadProperty(dpy, win, XA_WM_NAME, AnyPropertyType, 4096, &actualType, result);
        return result;
    }

    std::string X11WindowClass(Display *dpy, Window win){
        XClassHint hint = {};
        std::string result;
        if (XGetClassHint(dpy, win, &hint)) {
            if (hint.res_class != nullptr) {
                result = hint.res_class;
            } else if (hint.res_name != nullptr) {
                result = hint.res_name;
            }
            if (hint.res_name != nullptr) {
                XFree(hint.res_name);
            }
            if (hint.res_class != nullptr) {
                XFree(hint.res_class);
            }
        }
        return result;
    }

    int64_t X11WindowPid(Display *dpy, Window win){
        long value = 0;
        if (X11ReadCardinals(dpy, win, "_NET_WM_PID", &value, 1)) {
            return (int64_t)value;
        }
        return 0;
    }

    //_NET_FRAME_EXTENTS is left/top/right/bottom in pixels.
    bool X11FrameExtents(Display *dpy, Window win, X11Rect *extents){
        long values[4] = {0, 0, 0, 0};
        if (!X11ReadCardinals(dpy, win, "_NET_FRAME_EXTENTS", values, 4)) {
            return false;
        }
        extents->left = (int)values[0];
        extents->top = (int)values[1];
        extents->right = (int)values[2];
        extents->bottom = (int)values[3];
        return true;
    }

    //Walks up the reparenting chain until the child of root is reached.
    Window X11TopLevelAncestor(Display *dpy, Window win){
        Window current = win;
        for (int i = 0; i < 32; i++) {
            Window root = 0;
            Window parent = 0;
            Window *children = nullptr;
            unsigned int count = 0;
            if (!XQueryTree(dpy, current, &root, &parent, &children, &count)) {
                break;
            }
            if (children != nullptr) {
                XFree(children);
            }
            if (parent == 0 || parent == root) {
                return current;
            }
            current = parent;
        }
        return current;
    }

    //Outer window rectangle in root coordinates, matching the frame rectangle
    //that the Win32 helpers report.
    bool X11WindowFrameRect(Display *dpy, Window win, X11Rect *rect){
        XWindowAttributes attrs;
        if (!XGetWindowAttributes(dpy, win, &attrs)) {
            return false;
        }
        X11Rect extents;
        int clientX = 0;
        int clientY = 0;
        Window child = 0;
        if (X11FrameExtents(dpy, win, &extents)) {
            if (!XTranslateCoordinates(dpy, win, attrs.root, 0, 0, &clientX, &clientY, &child)) {
                return false;
            }
            rect->left = clientX - extents.left;
            rect->top = clientY - extents.top;
            rect->right = clientX + attrs.width + extents.right;
            rect->bottom = clientY + attrs.height + extents.bottom;
            return true;
        }
        Window top = X11TopLevelAncestor(dpy, win);
        XWindowAttributes topAttrs;
        if (!XGetWindowAttributes(dpy, top, &topAttrs)) {
            return false;
        }
        int x = 0;
        int y = 0;
        if (!XTranslateCoordinates(dpy, top, attrs.root, 0, 0, &x, &y, &child)) {
            return false;
        }
        rect->left = x;
        rect->top = y;
        rect->right = x + topAttrs.width;
        rect->bottom = y + topAttrs.height;
        return true;
    }

    std::vector<Window> X11QueryChildren(Display *dpy, Window win, bool viewableOnly){
        std::vector<Window> result;
        Window root = 0;
        Window parent = 0;
        Window *children = nullptr;
        unsigned int count = 0;
        if (!XQueryTree(dpy, win, &root, &parent, &children, &count)) {
            return result;
        }
        for (unsigned int i = 0; i < count; i++) {
            if (viewableOnly) {
                XWindowAttributes attrs;
                if (!XGetWindowAttributes(dpy, children[i], &attrs) || attrs.map_state != IsViewable) {
                    continue;
                }
            }
            result.push_back(children[i]);
        }
        if (children != nullptr) {
            XFree(children);
        }
        return result;
    }

    //_NET_CLIENT_LIST when the window manager supports EWMH, otherwise the
    //mapped top level windows of the root window.
    std::vector<Window> X11ClientList(Display *dpy, Window root){
        std::vector<Window> result;
        Atom actualType = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        int status = XGetWindowProperty(dpy, root, X11Atom(dpy, "_NET_CLIENT_LIST"), 0, 0x1FFFFFFF,
            False, XA_WINDOW, &actualType, &format, &count, &after, &data);
        if (status == Success && data != nullptr && actualType == XA_WINDOW) {
            auto list = reinterpret_cast<Window *>(data);
            result.assign(list, list + count);
            XFree(data);
        } else if (data != nullptr) {
            XFree(data);
        }
        if (!result.empty()) {
            return result;
        }
        //Without a reparenting window manager the children are the clients;
        //with one the frame is the child, so descend once to the real client.
        for (auto frame : X11QueryChildren(dpy, root, true)) {
            if (X11WindowPid(dpy, frame) != 0) {
                result.push_back(frame);
                continue;
            }
            bool found = false;
            for (auto child : X11QueryChildren(dpy, frame, true)) {
                if (X11WindowPid(dpy, child) != 0) {
                    result.push_back(child);
                    found = true;
                }
            }
            if (!found) {
                result.push_back(frame);
            }
        }
        return result;
    }

    Window X11ActiveWindow(Display *dpy){
        Window root = DefaultRootWindow(dpy);
        Window active = 0;
        Atom actualType = 0;
        int format = 0;
        unsigned long count = 0;
        unsigned long after = 0;
        unsigned char *data = nullptr;
        int status = XGetWindowProperty(dpy, root, X11Atom(dpy, "_NET_ACTIVE_WINDOW"), 0, 1,
            False, XA_WINDOW, &actualType, &format, &count, &after, &data);
        if (status == Success && data != nullptr) {
            if (actualType == XA_WINDOW && count == 1) {
                active = *reinterpret_cast<Window *>(data);
            }
            XFree(data);
        }
        if (active != 0) {
            return active;
        }
        Window focus = 0;
        int revert = 0;
        XGetInputFocus(dpy, &focus, &revert);
        if (focus == None || focus == PointerRoot) {
            return 0;
        }
        for (int i = 0; i < 32; i++) {
            Window rootOut = 0;
            Window parent = 0;
            Window *children = nullptr;
            unsigned int childCount = 0;
            if (!XQueryTree(dpy, focus, &rootOut, &parent, &children, &childCount)) {
                break;
            }
            if (children != nullptr) {
                XFree(children);
            }
            if (parent == 0 || parent == rootOut) {
                break;
            }
            focus = parent;
        }
        return focus;
    }

    void X11SendEventToWindow(Display *dpy, Window win, const char *messageType, long data0, long data1, long data2, long data3, long data4){
        XEvent event = {};
        event.xclient.type = ClientMessage;
        event.xclient.window = win;
        event.xclient.message_type = X11Atom(dpy, messageType);
        event.xclient.format = 32;
        event.xclient.data.l[0] = data0;
        event.xclient.data.l[1] = data1;
        event.xclient.data.l[2] = data2;
        event.xclient.data.l[3] = data3;
        event.xclient.data.l[4] = data4;
        XSendEvent(dpy, DefaultRootWindow(dpy), False,
            SubstructureNotifyMask | SubstructureRedirectMask, &event);
        XFlush(dpy);
    }

    uint8_t X11ChannelTo8(unsigned long pixel, unsigned long mask){
        if (mask == 0) {
            return 0;
        }
        int shift = 0;
        while (shift < 64 && ((mask >> shift) & 1UL) == 0) {
            shift++;
        }
        unsigned long maxValue = mask >> shift;
        if (maxValue == 0) {
            return 0;
        }
        unsigned long value = (pixel & mask) >> shift;
        if (maxValue == 0xFF) {
            return (uint8_t)value;
        }
        return (uint8_t)((value * 255 + maxValue / 2) / maxValue);
    }

    //Top-down BGRA pixels, same layout a 32bpp BMP row needs.
    struct X11ImageBuffer{
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bgra;

        bool load(XImage *image){
            width = image->width;
            height = image->height;
            if (width <= 0 || height <= 0) {
                return false;
            }
            bgra.resize((size_t)width * (size_t)height * 4);
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    unsigned long pixel = XGetPixel(image, x, y);
                    uint8_t *out = &bgra[((size_t)y * (size_t)width + (size_t)x) * 4];
                    out[0] = X11ChannelTo8(pixel, image->blue_mask);
                    out[1] = X11ChannelTo8(pixel, image->green_mask);
                    out[2] = X11ChannelTo8(pixel, image->red_mask);
                    out[3] = 255;
                }
            }
            return true;
        }

        //Composites the hardware cursor image at screen position origin.
        void overlayCursor(Display *dpy, int originX, int originY){
            XFixesCursorImage *cursor = XFixesGetCursorImage(dpy);
            if (cursor == nullptr) {
                return;
            }
            bool loaded = false;
            if (cursor->width > 0 && cursor->height > 0 && cursor->pixels != nullptr) {
                loaded = true;
            }
            if (loaded) {
                int left = cursor->x - cursor->xhot - originX;
                int top = cursor->y - cursor->yhot - originY;
                for (int y = 0; y < cursor->height; y++) {
                    for (int x = 0; x < cursor->width; x++) {
                        unsigned long argb = cursor->pixels[(size_t)y * (size_t)cursor->width + (size_t)x];
                        unsigned int alpha = (unsigned int)((argb >> 24) & 0xFF);
                        if (alpha == 0) {
                            continue;
                        }
                        int destX = left + x;
                        int destY = top + y;
                        if (destX < 0 || destY < 0 || destX >= width || destY >= height) {
                            continue;
                        }
                        unsigned int red = (unsigned int)((argb >> 16) & 0xFF);
                        unsigned int green = (unsigned int)((argb >> 8) & 0xFF);
                        unsigned int blue = (unsigned int)(argb & 0xFF);
                        uint8_t *out = &bgra[((size_t)destY * (size_t)width + (size_t)destX) * 4];
                        if (alpha == 255) {
                            out[0] = (uint8_t)blue;
                            out[1] = (uint8_t)green;
                            out[2] = (uint8_t)red;
                            out[3] = 255;
                        } else {
                            out[0] = (uint8_t)((blue * alpha + out[0] * (255 - alpha)) / 255);
                            out[1] = (uint8_t)((green * alpha + out[1] * (255 - alpha)) / 255);
                            out[2] = (uint8_t)((red * alpha + out[2] * (255 - alpha)) / 255);
                        }
                    }
                }
            }
            XFree(cursor);
        }
    };

    //Captures a root window region, the whole virtual desktop for x=0,y=0.
    bool X11CaptureRegion(Display *dpy, int x, int y, int width, int height,
        X11ImageBuffer &buffer, std::string &error){
        if (width <= 0 || height <= 0) {
            error = "Invalid capture size";
            return false;
        }
        Window root = DefaultRootWindow(dpy);
        X11ErrorTrap trap(dpy);
        XImage *image = XGetImage(dpy, root, x, y, (unsigned int)width, (unsigned int)height, AllPlanes, ZPixmap);
        int code = trap.finish();
        if (image == nullptr) {
            error = code != 0 ? X11ErrorString(dpy, code) : "XGetImage failed";
            return false;
        }
        bool ok = buffer.load(image);
        XDestroyImage(image);
        if (!ok) {
            error = "Unsupported XImage format";
        }
        return ok;
    }

    bool X11CaptureWindow(Display *dpy, Window win, X11ImageBuffer &buffer, std::string &error){
        XWindowAttributes attrs;
        if (!XGetWindowAttributes(dpy, win, &attrs)) {
            error = "Invalid window";
            return false;
        }
        if (attrs.map_state != IsViewable) {
            error = "Window is not viewable";
            return false;
        }
        if (attrs.width <= 0 || attrs.height <= 0) {
            error = "Window has empty size";
            return false;
        }
        X11ErrorTrap trap(dpy);
        XImage *image = XGetImage(dpy, win, 0, 0, (unsigned int)attrs.width, (unsigned int)attrs.height,
            AllPlanes, ZPixmap);
        int code = trap.finish();
        if (image == nullptr) {
            error = code != 0 ? X11ErrorString(dpy, code) : "XGetImage failed";
            return false;
        }
        bool ok = buffer.load(image);
        XDestroyImage(image);
        if (!ok) {
            error = "Unsupported XImage format";
        }
        return ok;
    }
}
#endif
