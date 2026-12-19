#pragma once

#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>
#include <pxprpc_rtbridge_base/init.hpp>

extern "C"{
#include <stdlib.h>
#include <unistd.h>
#include <uv.h>
}

#include "codec.hpp"
#include "system.hpp"
#include "scheduledtask.hpp"
#include "dialogs.hpp"

#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include "x11.hpp"
#include "event.hpp"
#include "screen.hpp"
#include "clipboard.hpp"
#include "input.hpp"
#include "window.hpp"
#endif

namespace pxprpc_linuxhelper{
    int inited = 0;

    //Linux counterpart of pxprpc_win32helpers. System and dialog helpers are
    //always available; screen, window, input and clipboard helpers need a X11
    //build (PXPRPC_LINUXHELPER_HAVE_X11, probed in def.cmake).
    void init(){
        if (inited) return;
        registerSystemFunctions();
        registerScheduledTaskFunctions();
        registerDialogFunctions();
#ifdef PXPRPC_LINUXHELPER_HAVE_X11
        X11GlobalInit();
        registerScreenFunctions();
        registerClipboardFunctions();
        registerInputFunctions();
        registerWindowFunctions();
#endif
        inited = 1;
    }
}
