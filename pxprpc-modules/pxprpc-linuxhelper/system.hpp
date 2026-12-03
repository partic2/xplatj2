#pragma once
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

extern "C" {
#include <dirent.h>
#include <limits.h>
#include <pwd.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>
}

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "codec.hpp"

#ifdef PXPRPC_LINUXHELPER_HAVE_X11
#include "x11.hpp"
#ifdef PXPRPC_LINUXHELPER_HAVE_XSS
extern "C" {
#include <X11/extensions/scrnsaver.h>
}
#endif
#endif

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    //Returns the value of a /proc/meminfo style "Key: 1234 kB" field in bytes.
    bool ReadMeminfoBytes(const std::string &meminfo, const char *key, int64_t *value){
        std::string prefix = std::string(key) + ":";
        size_t pos = meminfo.find(prefix);
        if (pos == std::string::npos) {
            return false;
        }
        pos += prefix.size();
        while (pos < meminfo.size() && (meminfo[pos] == ' ' || meminfo[pos] == '\t')) {
            pos++;
        }
        char *end = nullptr;
        long long amount = strtoll(meminfo.c_str() + pos, &end, 10);
        *value = (int64_t)amount * 1024;
        return true;
    }

    void getMemoryStatusRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string meminfo;
        if (!ReadFileToString("/proc/meminfo", meminfo)) {
            ret->reject("Cannot read /proc/meminfo: " + LastErrnoString());
            return;
        }
        int64_t totalPhys = 0;
        int64_t availPhys = 0;
        int64_t totalSwap = 0;
        int64_t freeSwap = 0;
        if (!ReadMeminfoBytes(meminfo, "MemTotal", &totalPhys)) {
            ret->reject("MemTotal is missing in /proc/meminfo");
            return;
        }
        if (!ReadMeminfoBytes(meminfo, "MemAvailable", &availPhys)) {
            if (!ReadMeminfoBytes(meminfo, "MemFree", &availPhys)) {
                availPhys = 0;
            }
        }
        ReadMeminfoBytes(meminfo, "SwapTotal", &totalSwap);
        ReadMeminfoBytes(meminfo, "SwapFree", &freeSwap);
        int32_t memoryLoad = 0;
        if (totalPhys > 0) {
            memoryLoad = (int32_t)((totalPhys - availPhys) * 100 / totalPhys);
        }
        auto ser = new pxprpc::Serializer();
        ser->prepareSerializing(64);
        ser->putLong(totalPhys);
        ser->putLong(availPhys);
        ser->putLong(totalSwap);
        ser->putLong(freeSwap);
        ser->putLong(totalPhys + totalSwap);
        ser->putLong(availPhys + freeSwap);
        ser->putInt(memoryLoad);
        ret->resolve(ser);
    }

    void getIdleTimeRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
#if defined(PXPRPC_LINUXHELPER_HAVE_X11) && defined(PXPRPC_LINUXHELPER_HAVE_XSS)
        Display *dpy = X11Display();
        if (dpy == nullptr) {
            ret->reject("Cannot open X display");
            return;
        }
        XScreenSaverInfo *info = XScreenSaverAllocInfo();
        if (info == nullptr) {
            ret->reject("XScreenSaverAllocInfo failed");
            return;
        }
        if (!XScreenSaverQueryInfo(dpy, DefaultRootWindow(dpy), info)) {
            XFree(info);
            ret->reject("XScreenSaverQueryInfo failed");
            return;
        }
        int64_t idleMs = (int64_t)info->idle;
        XFree(info);
        ret->resolve(idleMs);
#else
        ret->reject("Idle time requires the XScreenSaver extension");
#endif
    }

    std::string ReadFirstLine(const std::string &path){
        std::string content;
        if (!ReadFileToString(path, content)) {
            return std::string();
        }
        size_t end = content.find('\n');
        if (end != std::string::npos) {
            content.resize(end);
        }
        return TrimString(content);
    }

    //Battery information mirrored from the Win32 GetPowerStatus layout.
    void getPowerStatusRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        int32_t acLineStatus = 255;
        int32_t batteryFlag = 128;
        int32_t batteryLifePercent = 255;
        int32_t batteryLifeTime = 0;
        bool sawAcDevice = false;
        bool acOnline = false;
        DIR *dir = opendir("/sys/class/power_supply");
        if (dir == nullptr) {
            ret->reject("Cannot open /sys/class/power_supply: " + LastErrnoString());
            return;
        }
        struct dirent *entry = nullptr;
        while ((entry = readdir(dir)) != nullptr) {
            std::string name = entry->d_name;
            if (name == "." || name == "..") {
                continue;
            }
            std::string base = "/sys/class/power_supply/" + name;
            std::string type = ReadFirstLine(base + "/type");
            if (type == "Mains" || type == "USB" || type == "AC") {
                sawAcDevice = true;
                std::string online = ReadFirstLine(base + "/online");
                if (online == "1") {
                    acOnline = true;
                }
            } else if (type == "Battery") {
                std::string capacity = ReadFirstLine(base + "/capacity");
                std::string status = ReadFirstLine(base + "/status");
                if (!capacity.empty()) {
                    batteryLifePercent = (int32_t)strtol(capacity.c_str(), nullptr, 10);
                }
                batteryFlag = 0;
                if (status == "Charging") {
                    batteryFlag = 8;
                } else if (status == "Full") {
                    batteryFlag = 1;
                }
                if (batteryLifePercent <= 10) {
                    batteryFlag |= 4;
                } else if (batteryLifePercent <= 33) {
                    batteryFlag |= 2;
                } else {
                    batteryFlag |= 1;
                }
                std::string energyNow = ReadFirstLine(base + "/energy_now");
                std::string powerNow = ReadFirstLine(base + "/power_now");
                if (!energyNow.empty() && !powerNow.empty()) {
                    double energy = strtod(energyNow.c_str(), nullptr);
                    double power = strtod(powerNow.c_str(), nullptr);
                    if (power > 0) {
                        batteryLifeTime = (int32_t)(energy / power * 3600.0);
                    }
                }
            }
        }
        closedir(dir);
        if (sawAcDevice) {
            acLineStatus = acOnline ? 1 : 0;
        } else if (batteryFlag != 128) {
            acLineStatus = (batteryFlag & 8) != 0 ? 1 : 0;
        }
        auto ser = new pxprpc::Serializer();
        ser->prepareSerializing(32);
        ser->putInt(acLineStatus);
        ser->putInt(batteryFlag);
        ser->putInt(batteryLifePercent);
        ser->putInt(batteryLifeTime);
        ret->resolve(ser);
    }

    //Only the "open" verb maps to XDG; the pid of the launcher is returned.
    void shellExecuteRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string verb = para->nextString();
        std::string file = para->nextString();
        std::string parameters = para->nextString();
        std::string directory = para->nextString();
        para->nextInt();
        if (!verb.empty() && verb != "open") {
            ret->reject("Unsupported verb on Linux: " + verb);
            return;
        }
        if (file.empty()) {
            ret->reject("Empty file name");
            return;
        }
        std::vector<std::string> args;
        if (parameters.empty()) {
            std::string opener = FindInPath("xdg-open");
            if (opener.empty()) {
                opener = FindInPath("gio");
                if (opener.empty()) {
                    ret->reject("xdg-open is not installed");
                    return;
                }
                args.push_back(opener);
                args.push_back("open");
            } else {
                args.push_back(opener);
            }
            args.push_back(file);
        } else {
            std::string shell = FindInPath("sh");
            if (shell.empty()) {
                shell = "/bin/sh";
            }
            args.push_back(shell);
            args.push_back("-c");
            args.push_back(file + " " + parameters);
        }
        std::string error;
        pid_t pid = 0;
        if (!SpawnDetached(args, directory, &pid, error)) {
            ret->reject(error);
            return;
        }
        ret->resolve((int64_t)pid);
    }

    void getUserNameRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        const char *user = ::getenv("USER");
        if (user != nullptr && user[0] != '\0') {
            ret->resolve(std::string(user));
            return;
        }
        struct passwd pwd = {};
        struct passwd *result = nullptr;
        char buffer[4096];
        if (getpwuid_r(getuid(), &pwd, buffer, sizeof(buffer), &result) != 0 || result == nullptr) {
            ret->reject("Cannot resolve current user: " + LastErrnoString());
            return;
        }
        ret->resolve(std::string(result->pw_name));
    }

    void getComputerNameRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        char buffer[256] = {0};
        if (gethostname(buffer, sizeof(buffer) - 1) != 0) {
            ret->reject("gethostname failed: " + LastErrnoString());
            return;
        }
        ret->resolve(std::string(buffer));
    }

    void getTempPathRpc(NamedFunctionPPImpl1::Parameter *, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string path;
        const char *env = ::getenv("TMPDIR");
        if (env != nullptr && env[0] != '\0') {
            path = env;
        } else {
            path = "/tmp";
        }
        if (path.empty() || path.back() != '/') {
            path.push_back('/');
        }
        ret->resolve(path);
    }

    std::string HomeDir(){
        const char *home = ::getenv("HOME");
        if (home != nullptr && home[0] != '\0') {
            return std::string(home);
        }
        struct passwd pwd = {};
        struct passwd *result = nullptr;
        char buffer[4096];
        if (getpwuid_r(getuid(), &pwd, buffer, sizeof(buffer), &result) == 0 && result != nullptr) {
            return std::string(result->pw_dir);
        }
        return std::string();
    }

    std::string EnvironmentOr(const char *name, const std::string &fallback){
        const char *value = ::getenv(name);
        if (value != nullptr && value[0] != '\0') {
            return std::string(value);
        }
        return fallback;
    }

    //Reads ~/.config/user-dirs.dirs, an entry looks like XDG_DOCUMENTS_DIR="$HOME/Documents".
    std::string XdgUserDir(const std::string &key, const std::string &fallbackName){
        std::string home = HomeDir();
        std::string configPath = EnvironmentOr("XDG_CONFIG_HOME", home + "/.config") + "/user-dirs.dirs";
        std::string content;
        if (ReadFileToString(configPath, content)) {
            std::string prefix = key + "=";
            size_t start = 0;
            while (start < content.size()) {
                size_t end = content.find('\n', start);
                if (end == std::string::npos) {
                    end = content.size();
                }
                std::string line = TrimString(content.substr(start, end - start));
                start = end + 1;
                if (line.compare(0, prefix.size(), prefix) != 0) {
                    continue;
                }
                std::string value = TrimString(line.substr(prefix.size()));
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                    value = value.substr(1, value.size() - 2);
                }
                std::string homeToken = "$HOME";
                size_t tokenPos = value.find(homeToken);
                if (tokenPos != std::string::npos) {
                    value.replace(tokenPos, homeToken.size(), home);
                }
                if (!value.empty()) {
                    return value;
                }
            }
        }
        return home + "/" + fallbackName;
    }

    //Same lookup names as Win32 where a Linux equivalent exists.
    void getKnownFolderRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string name = para->nextString();
        for (auto &c : name) {
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
        }
        std::string home = HomeDir();
        if (home.empty()) {
            ret->reject("Cannot resolve home directory");
            return;
        }
        if (name == "desktop") {
            ret->resolve(XdgUserDir("XDG_DESKTOP_DIR", "Desktop"));
        } else if (name == "documents") {
            ret->resolve(XdgUserDir("XDG_DOCUMENTS_DIR", "Documents"));
        } else if (name == "downloads") {
            ret->resolve(XdgUserDir("XDG_DOWNLOAD_DIR", "Downloads"));
        } else if (name == "pictures") {
            ret->resolve(XdgUserDir("XDG_PICTURES_DIR", "Pictures"));
        } else if (name == "music") {
            ret->resolve(XdgUserDir("XDG_MUSIC_DIR", "Music"));
        } else if (name == "videos") {
            ret->resolve(XdgUserDir("XDG_VIDEOS_DIR", "Videos"));
        } else if (name == "public") {
            ret->resolve(XdgUserDir("XDG_PUBLICSHARE_DIR", "Public"));
        } else if (name == "templates") {
            ret->resolve(XdgUserDir("XDG_TEMPLATES_DIR", "Templates"));
        } else if (name == "profile") {
            ret->resolve(home);
        } else if (name == "appdata") {
            ret->resolve(EnvironmentOr("XDG_CONFIG_HOME", home + "/.config"));
        } else if (name == "localappdata") {
            ret->resolve(EnvironmentOr("XDG_DATA_HOME", home + "/.local/share"));
        } else if (name == "cache") {
            ret->resolve(EnvironmentOr("XDG_CACHE_HOME", home + "/.cache"));
        } else if (name == "programdata") {
            ret->resolve(std::string("/usr/share"));
        } else {
            ret->reject("Unknown known folder: " + name);
        }
    }

    //Win32 MB_* type bits, mapped onto zenity/kdialog dialogs.
    void messageBoxRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string title = para->nextString();
        std::string text = para->nextString();
        int32_t type = para->nextInt();
        pxprpc_rtbridge_host::runInNewThread([title, text, type, ret]()->void {
            const int32_t MB_ICONERROR = 0x10;
            const int32_t MB_ICONQUESTION = 0x20;
            const int32_t MB_ICONWARNING = 0x30;
            const int32_t MB_YESNO = 0x04;
            const int32_t MB_RETRYCANCEL = 0x05;
            bool question = (type & 0x0F) == MB_YESNO || (type & 0x0F) == MB_RETRYCANCEL ||
                (type & 0xF0) == MB_ICONQUESTION;
            std::vector<std::string> args;
            std::string zenity = FindInPath("zenity");
            std::string kdialog = FindInPath("kdialog");
            if (!zenity.empty()) {
                args.push_back(zenity);
                if (question) {
                    args.push_back("--question");
                } else if ((type & 0xF0) == MB_ICONERROR) {
                    args.push_back("--error");
                } else if ((type & 0xF0) == MB_ICONWARNING) {
                    args.push_back("--warning");
                } else {
                    args.push_back("--info");
                }
                args.push_back("--title");
                args.push_back(title);
                args.push_back("--text");
                args.push_back(text);
            } else if (!kdialog.empty()) {
                args.push_back(kdialog);
                args.push_back("--title");
                args.push_back(title);
                if (question) {
                    args.push_back("--yesno");
                } else {
                    args.push_back("--msgbox");
                }
                args.push_back(text);
            } else {
                std::string notify = FindInPath("notify-send");
                if (notify.empty()) {
                    rejectTS(ret, "No dialog tool found (zenity, kdialog or notify-send)");
                    return;
                }
                args.push_back(notify);
                args.push_back(title);
                args.push_back(text);
            }
            auto result = RunCommandCapture(args);
            if (!result.started) {
                rejectTS(ret, result.error);
                return;
            }
            if (question) {
                //IDYES 6 / IDNO 7, matching Win32 MessageBox return values.
                resolveTS(ret, (int32_t)(result.exitCode == 0 ? 6 : 7));
            } else {
                resolveTS(ret, (int32_t)1);
            }
        });
    }

    void registerSystemFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetMemoryStatus", getMemoryStatusRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetIdleTime", getIdleTimeRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetPowerStatus", getPowerStatusRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.ShellExecute", shellExecuteRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetUserName", getUserNameRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetComputerName", getComputerNameRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetTempPath", getTempPathRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetKnownFolder", getKnownFolderRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.MessageBox", messageBoxRpc)
        );
    }
}
