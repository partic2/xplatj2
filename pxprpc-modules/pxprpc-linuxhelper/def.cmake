# param 1 : the entry function
# param 2 : the source file to be included
if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
pxprpc_rtbridge_add_module(pxprpc_linuxhelper::init init.hpp)

#The X11 based helpers (screen/window/input/clipboard) are optional so the
#module still builds headless or for cross toolchains without X11 headers.
find_package(X11 QUIET)
if(X11_FOUND AND X11_Xrandr_FOUND AND X11_Xfixes_FOUND AND X11_XTest_FOUND)
pxprpc_rtbridge_add_compile_definition(PXPRPC_LINUXHELPER_HAVE_X11=1)
pxprpc_rtbridge_add_link_library(${X11_LIBRARIES} ${X11_Xrandr_LIB} ${X11_Xfixes_LIB} ${X11_XTest_LIB})
if(X11_Xinerama_FOUND)
pxprpc_rtbridge_add_compile_definition(PXPRPC_LINUXHELPER_HAVE_XINERAMA=1)
pxprpc_rtbridge_add_link_library(${X11_Xinerama_LIB})
endif()
if(X11_Xss_FOUND)
pxprpc_rtbridge_add_compile_definition(PXPRPC_LINUXHELPER_HAVE_XSS=1)
pxprpc_rtbridge_add_link_library(${X11_Xss_LIB})
endif()
else()
message(STATUS "pxprpc_linuxhelper: X11 development packages not found, only system/dialog helpers are built")
endif()
endif()
