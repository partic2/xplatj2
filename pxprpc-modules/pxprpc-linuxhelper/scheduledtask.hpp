#pragma once
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

extern "C" {
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
}

#include <string>

#include "codec.hpp"

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    //Linux scheduled task storage, mirroring the Win32 SetScheduledTask/GetScheduledTask API:
    // logon trigger -> XDG autostart desktop entry in ~/.config/autostart/<name>.desktop
    // boot trigger  -> systemd system unit in /etc/systemd/system/<name>.service,
    //                  enabled through a symlink in multi-user.target.wants.

    std::string TaskHomeDir(){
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

    bool ValidateTaskName(const std::string &name){
        if (name.empty() || name == "." || name == "..") {
            return false;
        }
        return name.find('/') == std::string::npos && name.find('\\') == std::string::npos;
    }

    std::string LogonTaskPath(const std::string &name, std::string &error){
        std::string home = TaskHomeDir();
        if (home.empty()) {
            error = "Cannot resolve home directory";
            return std::string();
        }
        const char *configHome = ::getenv("XDG_CONFIG_HOME");
        std::string base = (configHome != nullptr && configHome[0] != '\0')
            ? std::string(configHome)
            : home + "/.config";
        return base + "/autostart/" + name + ".desktop";
    }

    std::string BootTaskPath(const std::string &name){
        return "/etc/systemd/system/" + name + ".service";
    }

    bool EnsureDirectory(const std::string &path, std::string &error){
        if (path.empty() || path == "/") {
            return true;
        }
        struct stat st = {};
        if (stat(path.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                return true;
            }
            error = "Not a directory: " + path;
            return false;
        }
        size_t slash = path.find_last_of('/');
        if (slash != std::string::npos && slash > 0) {
            if (!EnsureDirectory(path.substr(0, slash), error)) {
                return false;
            }
        }
        if (::mkdir(path.c_str(), 0755) != 0 && errno != EEXIST) {
            error = "mkdir " + path + " failed: " + LastErrnoString();
            return false;
        }
        return true;
    }

    bool WriteWholeFile(const std::string &path, const std::string &content, std::string &error){
        int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            error = "Cannot write " + path + ": " + LastErrnoString();
            return false;
        }
        size_t written = 0;
        while (written < content.size()) {
            ssize_t got = ::write(fd, content.data() + written, content.size() - written);
            if (got < 0) {
                if (errno == EINTR) {
                    continue;
                }
                error = "Cannot write " + path + ": " + LastErrnoString();
                ::close(fd);
                return false;
            }
            written += (size_t)got;
        }
        if (::close(fd) != 0) {
            error = "Cannot close " + path + ": " + LastErrnoString();
            return false;
        }
        return true;
    }

    void RemoveBootEnableLinks(const std::string &name){
        DIR *dir = opendir("/etc/systemd/system");
        if (dir == nullptr) {
            return;
        }
        std::string suffix = ".wants";
        struct dirent *entry = nullptr;
        while ((entry = readdir(dir)) != nullptr) {
            std::string dirName = entry->d_name;
            if (dirName.size() <= suffix.size()) {
                continue;
            }
            if (dirName.compare(dirName.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            std::string linkPath = "/etc/systemd/system/" + dirName + "/" + name + ".service";
            ::unlink(linkPath.c_str());
        }
        closedir(dir);
    }

    bool EnableBootTask(const std::string &name, std::string &error){
        std::string wantsDir = "/etc/systemd/system/multi-user.target.wants";
        if (!EnsureDirectory(wantsDir, error)) {
            return false;
        }
        std::string unitPath = BootTaskPath(name);
        std::string linkPath = wantsDir + "/" + name + ".service";
        ::unlink(linkPath.c_str());
        if (::symlink(unitPath.c_str(), linkPath.c_str()) != 0) {
            error = "Cannot enable " + unitPath + ": " + LastErrnoString();
            return false;
        }
        return true;
    }

    bool IsBootTaskEnabled(const std::string &name){
        DIR *dir = opendir("/etc/systemd/system");
        if (dir == nullptr) {
            return false;
        }
        std::string suffix = ".wants";
        bool enabled = false;
        struct dirent *entry = nullptr;
        while ((entry = readdir(dir)) != nullptr) {
            std::string dirName = entry->d_name;
            if (dirName.size() <= suffix.size()) {
                continue;
            }
            if (dirName.compare(dirName.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            std::string linkPath = "/etc/systemd/system/" + dirName + "/" + name + ".service";
            if (::access(linkPath.c_str(), F_OK) == 0) {
                enabled = true;
                break;
            }
        }
        closedir(dir);
        return enabled;
    }

    bool RunDaemonReload(std::string &error){
        std::string systemctl = FindInPath("systemctl");
        if (systemctl.empty()) {
            error = "systemctl is not installed";
            return false;
        }
        auto result = RunCommandCapture({systemctl, "daemon-reload"});
        if (!result.started) {
            error = "Cannot run systemctl: " + result.error;
            return false;
        }
        if (result.exitCode != 0) {
            error = "systemctl daemon-reload failed with exit code " + std::to_string(result.exitCode);
            std::string output = TrimString(result.output);
            if (!output.empty()) {
                error += ": " + output;
            }
            return false;
        }
        return true;
    }

    //Hidden=true or X-GNOME-Autostart-enabled=false disables a desktop entry.
    bool IsDesktopEntryEnabled(const std::string &content){
        bool enabled = true;
        size_t start = 0;
        while (start < content.size()) {
            size_t end = content.find('\n', start);
            if (end == std::string::npos) {
                end = content.size();
            }
            std::string line = TrimString(content.substr(start, end - start));
            start = end + 1;
            size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            std::string key = TrimString(line.substr(0, eq));
            std::string value = TrimString(line.substr(eq + 1));
            if (key == "Hidden" && value == "true") {
                enabled = false;
            } else if (key == "X-GNOME-Autostart-enabled" && value == "false") {
                enabled = false;
            }
        }
        return enabled;
    }

    struct LinuxScheduledTaskInfo{
        int32_t exists = 0;
        std::string name;
        std::string path;
        int32_t state = 0;
        int32_t enabled = 0;
        int64_t lastRunTime = 0;
        int64_t nextRunTime = 0;
        int32_t lastTaskResult = 0;
        std::string content;
    };

    bool ReadExistingFile(const std::string &path, std::string &content, bool &exists, std::string &error){
        exists = false;
        struct stat st = {};
        if (stat(path.c_str(), &st) != 0) {
            if (errno == ENOENT) {
                return true;
            }
            error = "Cannot stat " + path + ": " + LastErrnoString();
            return false;
        }
        if (!S_ISREG(st.st_mode)) {
            error = "Not a regular file: " + path;
            return false;
        }
        if (!ReadFileToString(path, content)) {
            error = "Cannot read " + path + ": " + LastErrnoString();
            return false;
        }
        exists = true;
        return true;
    }

    //Looks up the logon entry first, then the boot unit.
    bool QueryLinuxScheduledTask(const std::string &name, LinuxScheduledTaskInfo &info, std::string &error){
        if (!ValidateTaskName(name)) {
            error = "Invalid task name: " + name;
            return false;
        }
        std::string logonPath = LogonTaskPath(name, error);
        if (logonPath.empty()) {
            return false;
        }
        std::string content;
        bool exists = false;
        if (!ReadExistingFile(logonPath, content, exists, error)) {
            return false;
        }
        if (exists) {
            info.exists = 1;
            info.name = name;
            info.path = logonPath;
            info.enabled = IsDesktopEntryEnabled(content) ? 1 : 0;
            info.state = info.enabled ? 3 : 1;
            info.content = content;
            return true;
        }
        std::string bootPath = BootTaskPath(name);
        if (!ReadExistingFile(bootPath, content, exists, error)) {
            return false;
        }
        if (exists) {
            info.exists = 1;
            info.name = name;
            info.path = bootPath;
            info.enabled = IsBootTaskEnabled(name) ? 1 : 0;
            info.state = info.enabled ? 3 : 1;
            info.content = content;
            return true;
        }
        info.exists = 0;
        return true;
    }

    void setScheduledTaskRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string name = para->nextString();
        std::string trigger = para->nextString();
        std::string content = para->nextString();
        int32_t enabled = para->nextInt();
        if (!ValidateTaskName(name)) {
            ret->reject("Invalid task name: " + name);
            return;
        }
        if (trigger != "logon" && trigger != "boot") {
            ret->reject("Unknown trigger type: " + trigger);
            return;
        }
        if (content.empty()) {
            ret->reject("Empty task content");
            return;
        }
        pxprpc_rtbridge_host::threadPoolRun([name, trigger, content, enabled, ret]()->void {
            std::string error;
            if (trigger == "logon") {
                std::string path = LogonTaskPath(name, error);
                if (path.empty()) {
                    rejectTS(ret, error);
                    return;
                }
                size_t slash = path.find_last_of('/');
                if (slash != std::string::npos && !EnsureDirectory(path.substr(0, slash), error)) {
                    rejectTS(ret, error);
                    return;
                }
                if (!WriteWholeFile(path, content, error)) {
                    rejectTS(ret, error);
                    return;
                }
                resolveTS(ret);
                return;
            }
            std::string path = BootTaskPath(name);
            if (!EnsureDirectory("/etc/systemd/system", error)) {
                rejectTS(ret, error);
                return;
            }
            if (!WriteWholeFile(path, content, error)) {
                rejectTS(ret, error);
                return;
            }
            if (enabled) {
                if (!EnableBootTask(name, error)) {
                    rejectTS(ret, error);
                    return;
                }
            } else {
                RemoveBootEnableLinks(name);
            }
            if (!RunDaemonReload(error)) {
                rejectTS(ret, error);
                return;
            }
            resolveTS(ret);
        });
    }

    void getScheduledTaskRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string name = para->nextString();
        pxprpc_rtbridge_host::threadPoolRun([name, ret]()->void {
            LinuxScheduledTaskInfo info;
            std::string error;
            if (!QueryLinuxScheduledTask(name, info, error)) {
                rejectTS(ret, error);
                return;
            }
            auto ser = new pxprpc::Serializer();
            ser->prepareSerializing(256);
            ser->putInt(info.exists);
            ser->putString(info.name);
            ser->putString(info.path);
            ser->putInt(info.state);
            ser->putInt(info.enabled);
            ser->putLong(info.lastRunTime);
            ser->putLong(info.nextRunTime);
            ser->putInt(info.lastTaskResult);
            ser->putString(info.content);
            resolveTS(ret, ser);
        });
    }

    void registerScheduledTaskFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SetScheduledTask", setScheduledTaskRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.GetScheduledTask", getScheduledTaskRpc)
        );
    }
}
