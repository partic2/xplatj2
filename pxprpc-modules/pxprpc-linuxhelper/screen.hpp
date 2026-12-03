#pragma once
#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>
#include <pxprpc_rtbridge_base/init.hpp>

#include <cstdint>
#include <string>

#include "codec.hpp"
#include "x11.hpp"

#ifdef PXPRPC_LINUXHELPER_HAVE_XINERAMA
extern "C" {
#include <X11/extensions/Xinerama.h>
}
#endif

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    #pragma pack(push, 1)
    struct X11BmpFileHeader{
        uint16_t type;
        uint32_t size;
        uint16_t reserved1;
        uint16_t reserved2;
        uint32_t offBits;
    };
    struct X11BmpInfoHeader{
        uint32_t size;
        int32_t width;
        int32_t height;
        uint16_t planes;
        uint16_t bitCount;
        uint32_t compression;
        uint32_t sizeImage;
        int32_t xPelsPerMeter;
        int32_t yPelsPerMeter;
        uint32_t clrUsed;
        uint32_t clrImportant;
    };
    #pragma pack(pop)

    //Writes a bottom-up 32bpp BMP, same pixel format the Win32 helper emits.
    //Returns the required byte count, which may exceed the chunk size.
    int X11WriteBmp(const X11ImageBuffer &buffer, pxprpc_rtbridge_base::MemoryChunkOutputStream &output){
        int stride = buffer.width * 4;
        int dataSize = stride * buffer.height;
        X11BmpFileHeader fileHeader = {};
        fileHeader.type = 0x4D42;
        fileHeader.size = (uint32_t)(sizeof(X11BmpFileHeader) + sizeof(X11BmpInfoHeader) + dataSize);
        fileHeader.offBits = (uint32_t)(sizeof(X11BmpFileHeader) + sizeof(X11BmpInfoHeader));
        X11BmpInfoHeader infoHeader = {};
        infoHeader.size = sizeof(X11BmpInfoHeader);
        infoHeader.width = buffer.width;
        infoHeader.height = buffer.height;
        infoHeader.planes = 1;
        infoHeader.bitCount = 32;
        infoHeader.compression = 0;
        infoHeader.sizeImage = (uint32_t)dataSize;
        output.write(&fileHeader, sizeof(fileHeader));
        output.write(&infoHeader, sizeof(infoHeader));
        for (int y = buffer.height - 1; y >= 0; y--) {
            output.write(const_cast<uint8_t *>(buffer.bgra.data()) + (size_t)y * (size_t)stride, stride);
        }
        return (int)fileHeader.size;
    }

    void captureRootToChunk(pxprpc_rtbridge_base::MemoryChunk *chunk, int includeCursor,
        NamedFunctionPPImpl1::AsyncReturn *ret){
        pxprpc_rtbridge_host::threadPoolRun([chunk, includeCursor, ret]()->void {
            Display *dpy = X11Display();
            if (dpy == nullptr) {
                rejectTS(ret, "Cannot open X display");
                return;
            }
            int width = DisplayWidth(dpy, DefaultScreen(dpy));
            int height = DisplayHeight(dpy, DefaultScreen(dpy));
            if (width <= 0 || height <= 0) {
                Window root = DefaultRootWindow(dpy);
                XWindowAttributes attrs;
                if (!XGetWindowAttributes(dpy, root, &attrs)) {
                    rejectTS(ret, "Cannot query root window");
                    return;
                }
                width = attrs.width;
                height = attrs.height;
            }
            X11ImageBuffer buffer;
            std::string error;
            if (!X11CaptureRegion(dpy, 0, 0, width, height, buffer, error)) {
                rejectTS(ret, error);
                return;
            }
            if (includeCursor != 0) {
                buffer.overlayCursor(dpy, 0, 0);
            }
            pxprpc_rtbridge_base::MemoryChunkOutputStream output;
            output.target(chunk);
            resolveTS(ret, (int32_t)X11WriteBmp(buffer, output));
        });
    }

    void takeScreenShotRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto chunk = static_cast<pxprpc_rtbridge_base::MemoryChunk *>(para->nextObject());
        if (chunk == nullptr) {
            ret->reject("Invalid memory chunk");
            return;
        }
        captureRootToChunk(chunk, 0, ret);
    }

    void captureScreenRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto chunk = static_cast<pxprpc_rtbridge_base::MemoryChunk *>(para->nextObject());
        int includeCursor = para->nextInt();
        if (chunk == nullptr) {
            ret->reject("Invalid memory chunk");
            return;
        }
        captureRootToChunk(chunk, includeCursor, ret);
    }

    //flags is accepted for source compatibility with the Win32 helper and
    //ignored: X11 captures the window content directly.
    void captureWindowRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        Window win = (Window)para->nextLong();
        auto chunk = static_cast<pxprpc_rtbridge_base::MemoryChunk *>(para->nextObject());
        para->nextInt();
        if (chunk == nullptr) {
            ret->reject("Invalid memory chunk");
            return;
        }
        pxprpc_rtbridge_host::threadPoolRun([win, chunk, ret]()->void {
            Display *dpy = X11Display();
            if (dpy == nullptr) {
                rejectTS(ret, "Cannot open X display");
                return;
            }
            X11ImageBuffer buffer;
            std::string error;
            if (!X11CaptureWindow(dpy, win, buffer, error)) {
                rejectTS(ret, error);
                return;
            }
            pxprpc_rtbridge_base::MemoryChunkOutputStream output;
            output.target(chunk);
            resolveTS(ret, (int32_t)X11WriteBmp(buffer, output));
        });
    }

    struct X11MonitorInfo{
        int64_t handle = 0;
        int primary = 0;
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
        int dpiX = 96;
        int dpiY = 96;
    };

    std::vector<X11MonitorInfo> X11QueryMonitors(Display *dpy){
        std::vector<X11MonitorInfo> result;
        int major = 0;
        int minor = 0;
        if (XRRQueryVersion(dpy, &major, &minor) && (major > 1 || (major == 1 && minor >= 5))) {
            int count = 0;
            XRRMonitorInfo *monitors = XRRGetMonitors(dpy, DefaultRootWindow(dpy), True, &count);
            if (monitors != nullptr) {
                for (int i = 0; i < count; i++) {
                    XRRMonitorInfo &monitor = monitors[i];
                    X11MonitorInfo info;
                    info.handle = (int64_t)monitor.name;
                    info.primary = monitor.primary ? 1 : 0;
                    info.left = monitor.x;
                    info.top = monitor.y;
                    info.right = monitor.x + monitor.width;
                    info.bottom = monitor.y + monitor.height;
                    info.dpiX = monitor.mwidth > 0 ? (int)(monitor.width * 25.4 / monitor.mwidth + 0.5) : 96;
                    info.dpiY = monitor.mheight > 0 ? (int)(monitor.height * 25.4 / monitor.mheight + 0.5) : 96;
                    result.push_back(info);
                }
                XRRFreeMonitors(monitors);
            }
        }
        if (!result.empty()) {
            return result;
        }
#ifdef PXPRPC_LINUXHELPER_HAVE_XINERAMA
        int screens = 0;
        if (XineramaIsActive(dpy)) {
            XineramaScreenInfo *infos = XineramaQueryScreens(dpy, &screens);
            if (infos != nullptr) {
                for (int i = 0; i < screens; i++) {
                    X11MonitorInfo info;
                    info.handle = i;
                    info.primary = i == 0 ? 1 : 0;
                    info.left = infos[i].x_org;
                    info.top = infos[i].y_org;
                    info.right = infos[i].x_org + infos[i].width;
                    info.bottom = infos[i].y_org + infos[i].height;
                    result.push_back(info);
                }
                XFree(infos);
            }
        }
#endif
        if (!result.empty()) {
            return result;
        }
        X11MonitorInfo info;
        info.handle = 0;
        info.primary = 1;
        info.left = 0;
        info.top = 0;
        info.right = DisplayWidth(dpy, DefaultScreen(dpy));
        info.bottom = DisplayHeight(dpy, DefaultScreen(dpy));
        result.push_back(info);
        return result;
    }

    void getMonitorsRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        auto monitors = X11QueryMonitors(dpy);
        auto result = new pxprpc::TableSerializer();
        result->setColumnsInfo("liiiiiiiiiii",
            {"handle", "primary", "left", "top", "right", "bottom",
             "workLeft", "workTop", "workRight", "workBottom", "dpiX", "dpiY"});
        for (auto &monitor : monitors) {
            result->addValue(monitor.handle);
            result->addValue((int32_t)monitor.primary);
            result->addValue((int32_t)monitor.left);
            result->addValue((int32_t)monitor.top);
            result->addValue((int32_t)monitor.right);
            result->addValue((int32_t)monitor.bottom);
            //X11 exposes no per monitor work area, panels are managed per output
            //by the desktop environment only.
            result->addValue((int32_t)monitor.left);
            result->addValue((int32_t)monitor.top);
            result->addValue((int32_t)monitor.right);
            result->addValue((int32_t)monitor.bottom);
            result->addValue((int32_t)monitor.dpiX);
            result->addValue((int32_t)monitor.dpiY);
        }
        ret->resolve(result->buildSer());
        delete result;
    }

    void getCursorPosRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        Window root = DefaultRootWindow(dpy);
        Window rootOut = 0;
        Window child = 0;
        int rootX = 0;
        int rootY = 0;
        int winX = 0;
        int winY = 0;
        unsigned int mask = 0;
        if (!XQueryPointer(dpy, root, &rootOut, &child, &rootX, &rootY, &winX, &winY, &mask)) {
            ret->reject("XQueryPointer failed");
            return;
        }
        auto ser = new pxprpc::Serializer();
        ser->prepareSerializing(16);
        ser->putInt(rootX);
        ser->putInt(rootY);
        ret->resolve(ser);
    }

    void registerScreenFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.TakeScreenShot", takeScreenShotRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.CaptureScreen", captureScreenRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.CaptureWindow", captureWindowRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetMonitors", getMonitorsRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetCursorPos", getCursorPosRpc)
        );
    }
}
#endif
