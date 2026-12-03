#pragma once
#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

extern "C" {
#include <poll.h>
#include <unistd.h>
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>

#include "codec.hpp"
#include "x11.hpp"

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    enum ClipboardTaskType{
        CLIPBOARD_TASK_NONE = 0,
        CLIPBOARD_TASK_SET = 1,
        CLIPBOARD_TASK_GET = 2,
    };

    struct ClipboardTask{
        int type = CLIPBOARD_TASK_NONE;
        std::string text;
        std::string result;
        std::string error;
        bool ok = true;
        bool done = false;
    };

    struct ClipboardService{
        //Written by the clipboard thread before the ready semaphore is posted.
        bool started = false;
        std::string startError;
        Display *dpy = nullptr;
        Window win = 0;
        Atom clipboardAtom = 0;
        Atom utf8Atom = 0;
        Atom textAtom = 0;
        Atom targetsAtom = 0;
        Atom incrAtom = 0;
        int xfixesEventBase = -1;

        std::mutex contentLock;
        std::string content;

        //XFixes selection notify count, stands in for the Win32 sequence number.
        std::atomic<int64_t> sequence{0};

        std::mutex taskLock;
        std::condition_variable taskCond;
        ClipboardTask *pendingTask = nullptr;
    };

    ClipboardService clipboardService;
    std::mutex clipboardStartLock;
    int clipboardWakePipe[2] = {-1, -1};
    uv_sem_t clipboardReadySem;

    void ClipboardWake(){
        if (clipboardWakePipe[1] >= 0) {
            char byte = 1;
            ssize_t ignored = ::write(clipboardWakePipe[1], &byte, 1);
            (void)ignored;
        }
    }

    //Serves TARGETS plus the text targets from the owned clipboard content.
    void ClipboardServeRequest(XSelectionRequestEvent *request){
        ClipboardService &svc = clipboardService;
        XSelectionEvent notify = {};
        notify.type = SelectionNotify;
        notify.display = svc.dpy;
        notify.requestor = request->requestor;
        notify.selection = request->selection;
        notify.target = request->target;
        notify.property = request->property;
        notify.time = request->time;
        if (request->property == None) {
            notify.property = None;
        } else if (request->target == svc.targetsAtom) {
            Atom supported[4] = {svc.utf8Atom, svc.textAtom, XA_STRING, svc.targetsAtom};
            XChangeProperty(svc.dpy, request->requestor, request->property, XA_ATOM, 32,
                PropModeReplace, reinterpret_cast<unsigned char *>(supported), 4);
        } else if (request->target == svc.utf8Atom || request->target == svc.textAtom ||
            request->target == XA_STRING) {
            std::string content;
            {
                std::lock_guard<std::mutex> guard(svc.contentLock);
                content = svc.content;
            }
            XChangeProperty(svc.dpy, request->requestor, request->property, request->target, 8,
                PropModeReplace, reinterpret_cast<const unsigned char *>(content.data()), (int)content.size());
        } else {
            notify.property = None;
        }
        XSendEvent(svc.dpy, request->requestor, False, 0, reinterpret_cast<XEvent *>(&notify));
        XFlush(svc.dpy);
    }

    void ClipboardCountOwnerChange(XEvent &event){
        ClipboardService &svc = clipboardService;
        if (svc.xfixesEventBase >= 0 && event.type == svc.xfixesEventBase + XFixesSelectionNotify) {
            auto selection = reinterpret_cast<XFixesSelectionNotifyEvent *>(&event);
            if (selection->selection == svc.clipboardAtom) {
                svc.sequence.fetch_add(1);
            }
        }
    }

    void ClipboardPumpEvents(){
        ClipboardService &svc = clipboardService;
        while (XPending(svc.dpy) > 0) {
            XEvent event;
            XNextEvent(svc.dpy, &event);
            if (event.type == SelectionRequest) {
                ClipboardServeRequest(&event.xselectionrequest);
            } else {
                ClipboardCountOwnerChange(event);
            }
        }
    }

    //Blocking read of the CLIPBOARD selection as UTF-8 text.
    bool ClipboardReadText(std::string &result, std::string &error){
        ClipboardService &svc = clipboardService;
        Window owner = XGetSelectionOwner(svc.dpy, svc.clipboardAtom);
        if (owner == None) {
            result.clear();
            return true;
        }
        if (owner == svc.win) {
            std::lock_guard<std::mutex> guard(svc.contentLock);
            result = svc.content;
            return true;
        }
        Atom property = XInternAtom(svc.dpy, "PXPRPC_LINUXHELPER_CLIPBOARD", False);
        XDeleteProperty(svc.dpy, svc.win, property);
        XConvertSelection(svc.dpy, svc.clipboardAtom, svc.utf8Atom, property, svc.win, CurrentTime);
        XFlush(svc.dpy);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (std::chrono::steady_clock::now() < deadline) {
            while (XPending(svc.dpy) > 0) {
                XEvent event;
                XNextEvent(svc.dpy, &event);
                if (event.type == SelectionNotify) {
                    if (event.xselection.selection != svc.clipboardAtom) {
                        continue;
                    }
                    if (event.xselection.property == None) {
                        error = "Clipboard owner cannot provide UTF8_STRING";
                        return false;
                    }
                    Atom actualType = 0;
                    int format = 0;
                    unsigned long count = 0;
                    unsigned long after = 0;
                    unsigned char *data = nullptr;
                    int status = XGetWindowProperty(svc.dpy, svc.win, event.xselection.property,
                        0, 0x1FFFFFFF, True, AnyPropertyType, &actualType, &format, &count, &after, &data);
                    if (status != Success || data == nullptr) {
                        if (data != nullptr) {
                            XFree(data);
                        }
                        error = "Cannot read clipboard property";
                        return false;
                    }
                    if (actualType == svc.incrAtom) {
                        XFree(data);
                        error = "Incremental clipboard transfer is not supported";
                        return false;
                    }
                    result.assign(reinterpret_cast<char *>(data), count);
                    while (!result.empty() && result.back() == '\0') {
                        result.pop_back();
                    }
                    XFree(data);
                    return true;
                }
                if (event.type == SelectionRequest) {
                    ClipboardServeRequest(&event.xselectionrequest);
                } else {
                    ClipboardCountOwnerChange(event);
                }
            }
            struct pollfd fd;
            fd.fd = ConnectionNumber(svc.dpy);
            fd.events = POLLIN;
            fd.revents = 0;
            poll(&fd, 1, 20);
        }
        error = "Clipboard read timeout";
        return false;
    }

    void ClipboardTaskSet(ClipboardTask *task){
        ClipboardService &svc = clipboardService;
        {
            std::lock_guard<std::mutex> guard(svc.contentLock);
            svc.content = task->text;
        }
        XSetSelectionOwner(svc.dpy, svc.clipboardAtom, svc.win, CurrentTime);
        XFlush(svc.dpy);
        if (XGetSelectionOwner(svc.dpy, svc.clipboardAtom) != svc.win) {
            task->ok = false;
            task->error = "Failed to take CLIPBOARD ownership";
        }
    }

    void ClipboardRunTask(ClipboardTask *task){
        if (task->type == CLIPBOARD_TASK_SET) {
            ClipboardTaskSet(task);
        } else if (task->type == CLIPBOARD_TASK_GET) {
            task->ok = ClipboardReadText(task->result, task->error);
        }
        {
            std::lock_guard<std::mutex> guard(clipboardService.taskLock);
            task->done = true;
        }
        clipboardService.taskCond.notify_all();
    }

    //Owns the CLIPBOARD selection and answers paste requests, so it has to
    //live in its own thread with a dedicated Display connection.
    void ClipboardThreadMain(){
        ClipboardService &svc = clipboardService;
        Display *dpy = XOpenDisplay(nullptr);
        if (dpy == nullptr) {
            svc.startError = "Cannot open X display";
            uv_sem_post(&clipboardReadySem);
            return;
        }
        svc.dpy = dpy;
        int screen = DefaultScreen(dpy);
        svc.win = XCreateSimpleWindow(dpy, RootWindow(dpy, screen), -10, -10, 1, 1, 0, 0, 0);
        svc.clipboardAtom = XInternAtom(dpy, "CLIPBOARD", False);
        svc.utf8Atom = XInternAtom(dpy, "UTF8_STRING", False);
        svc.textAtom = XInternAtom(dpy, "TEXT", False);
        svc.targetsAtom = XInternAtom(dpy, "TARGETS", False);
        svc.incrAtom = XInternAtom(dpy, "INCR", False);
        int errorBase = 0;
        int eventBase = 0;
        if (XFixesQueryExtension(dpy, &eventBase, &errorBase)) {
            svc.xfixesEventBase = eventBase;
            XFixesSelectSelectionInput(dpy, RootWindow(dpy, screen), svc.clipboardAtom,
                XFixesSetSelectionOwnerNotifyMask);
        }
        XFlush(dpy);
        svc.started = true;
        uv_sem_post(&clipboardReadySem);
        while (true) {
            ClipboardPumpEvents();
            ClipboardTask *task = nullptr;
            {
                std::lock_guard<std::mutex> guard(svc.taskLock);
                task = svc.pendingTask;
                svc.pendingTask = nullptr;
            }
            if (task != nullptr) {
                ClipboardRunTask(task);
                continue;
            }
            struct pollfd fds[2];
            fds[0].fd = ConnectionNumber(dpy);
            fds[0].events = POLLIN;
            fds[0].revents = 0;
            fds[1].fd = clipboardWakePipe[0];
            fds[1].events = POLLIN;
            fds[1].revents = 0;
            poll(fds, 2, 200);
            if ((fds[1].revents & POLLIN) != 0) {
                char buffer[64];
                while (::read(clipboardWakePipe[0], buffer, sizeof(buffer)) > 0) {
                }
            }
        }
    }

    bool EnsureClipboardService(std::string &error){
        std::lock_guard<std::mutex> guard(clipboardStartLock);
        if (clipboardService.started) {
            return true;
        }
        if (!clipboardService.startError.empty()) {
            error = clipboardService.startError;
            return false;
        }
        if (::pipe(clipboardWakePipe) != 0) {
            error = LastErrnoString();
            clipboardService.startError = error;
            return false;
        }
        for (int i = 0; i < 2; i++) {
            int flags = ::fcntl(clipboardWakePipe[i], F_GETFL, 0);
            if (flags >= 0) {
                ::fcntl(clipboardWakePipe[i], F_SETFL, flags | O_NONBLOCK);
            }
        }
        uv_sem_init(&clipboardReadySem, 0);
        pxprpc_rtbridge_host::runInNewThread([]()->void {
            ClipboardThreadMain();
        });
        uv_sem_wait(&clipboardReadySem);
        uv_sem_destroy(&clipboardReadySem);
        if (!clipboardService.started) {
            if (clipboardService.startError.empty()) {
                clipboardService.startError = "Clipboard service failed to start";
            }
            error = clipboardService.startError;
            return false;
        }
        return true;
    }

    //Runs one request on the clipboard thread and waits for it.
    bool ClipboardSubmitTask(ClipboardTask &task, std::string &error){
        std::unique_lock<std::mutex> lock(clipboardService.taskLock);
        if (clipboardService.pendingTask != nullptr) {
            error = "Another clipboard request is in progress";
            return false;
        }
        clipboardService.pendingTask = &task;
        ClipboardWake();
        clipboardService.taskCond.wait(lock, [&task]()->bool {
            return task.done;
        });
        return true;
    }

    void getClipboardTextRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        pxprpc_rtbridge_host::threadPoolRun([ret]()->void {
            std::string error;
            if (!EnsureClipboardService(error)) {
                rejectTS(ret, error);
                return;
            }
            ClipboardTask task;
            task.type = CLIPBOARD_TASK_GET;
            if (!ClipboardSubmitTask(task, error)) {
                rejectTS(ret, error);
                return;
            }
            if (!task.ok) {
                rejectTS(ret, task.error);
                return;
            }
            resolveTS(ret, task.result);
        });
    }

    void setClipboardTextRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto text = para->nextString();
        pxprpc_rtbridge_host::threadPoolRun([text, ret]()->void {
            std::string error;
            if (!EnsureClipboardService(error)) {
                rejectTS(ret, error);
                return;
            }
            ClipboardTask task;
            task.type = CLIPBOARD_TASK_SET;
            task.text = text;
            if (!ClipboardSubmitTask(task, error)) {
                rejectTS(ret, error);
                return;
            }
            if (!task.ok) {
                rejectTS(ret, task.error);
                return;
            }
            resolveTS(ret);
        });
    }

    void getClipboardSequenceNumberRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string error;
        if (!EnsureClipboardService(error)) {
            ret->reject(error);
            return;
        }
        ret->resolve(clipboardService.sequence.load());
    }

    void registerClipboardFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetClipboardText", getClipboardTextRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetClipboardText", setClipboardTextRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetClipboardSequenceNumber", getClipboardSequenceNumberRpc)
        );
    }
}
#endif
