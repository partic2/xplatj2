#pragma once
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

extern "C" {
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
}

#include <string>
#include <vector>

namespace pxprpc_linuxhelper{
    std::string ErrnoString(int code){
        return std::string(strerror(code)) + " (" + std::to_string(code) + ")";
    }

    std::string LastErrnoString(){
        return ErrnoString(errno);
    }

    //Read whole small file, used for /proc and /sys virtual files.
    bool ReadFileToString(const std::string &path, std::string &out){
        int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) {
            return false;
        }
        char buffer[4096];
        ssize_t got;
        out.clear();
        while ((got = ::read(fd, buffer, sizeof(buffer))) > 0) {
            out.append(buffer, (size_t)got);
            if (out.size() > 1024 * 1024) {
                break;
            }
        }
        bool ok = got >= 0;
        ::close(fd);
        return ok;
    }

    std::string TrimString(const std::string &value){
        size_t begin = 0;
        size_t end = value.size();
        while (begin < end && (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r' || value[begin] == '\n')) {
            begin++;
        }
        while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r' || value[end - 1] == '\n')) {
            end--;
        }
        return value.substr(begin, end - begin);
    }

    //Search an executable in PATH, returns absolute path or empty string.
    std::string FindInPath(const std::string &name){
        if (name.empty()) {
            return std::string();
        }
        if (name.find('/') != std::string::npos) {
            return ::access(name.c_str(), X_OK) == 0 ? name : std::string();
        }
        const char *path = ::getenv("PATH");
        if (path == nullptr) {
            path = "/usr/local/bin:/usr/bin:/bin";
        }
        std::string pathList = path;
        size_t start = 0;
        while (start <= pathList.size()) {
            size_t end = pathList.find(':', start);
            if (end == std::string::npos) {
                end = pathList.size();
            }
            std::string dir = pathList.substr(start, end - start);
            if (!dir.empty()) {
                std::string candidate = dir + "/" + name;
                if (::access(candidate.c_str(), X_OK) == 0) {
                    return candidate;
                }
            }
            start = end + 1;
        }
        return std::string();
    }

    struct CommandResult{
        bool started = false;
        int exitCode = -1;
        std::string output;
        std::string error;
    };

    //Runs a command and captures its stdout. Blocks until the command exits,
    //so callers must stay off the host event loop thread.
    CommandResult RunCommandCapture(const std::vector<std::string> &args){
        CommandResult result;
        if (args.empty()) {
            result.error = "Empty command";
            return result;
        }
        int fds[2];
        if (::pipe(fds) != 0) {
            result.error = LastErrnoString();
            return result;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
        std::vector<char *> argv;
        argv.reserve(args.size() + 1);
        for (auto &arg : args) {
            argv.push_back(const_cast<char *>(arg.c_str()));
        }
        argv.push_back(nullptr);
        pid_t pid = 0;
        int err = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(fds[1]);
        if (err != 0) {
            ::close(fds[0]);
            result.error = ErrnoString(err);
            return result;
        }
        result.started = true;
        char buffer[4096];
        ssize_t got;
        while ((got = ::read(fds[0], buffer, sizeof(buffer))) > 0) {
            result.output.append(buffer, (size_t)got);
        }
        ::close(fds[0]);
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        if (WIFEXITED(status)) {
            result.exitCode = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            result.exitCode = 128 + WTERMSIG(status);
        }
        return result;
    }

    //Starts a detached process (double fork, stdio to /dev/null) so no zombie
    //remains and the RPC call returns immediately.
    bool SpawnDetached(const std::vector<std::string> &args, const std::string &workingDir, pid_t *outPid, std::string &error){
        if (args.empty()) {
            error = "Empty command";
            return false;
        }
        std::vector<char *> argv;
        argv.reserve(args.size() + 1);
        for (auto &arg : args) {
            argv.push_back(const_cast<char *>(arg.c_str()));
        }
        argv.push_back(nullptr);
        pid_t first = ::fork();
        if (first < 0) {
            error = LastErrnoString();
            return false;
        }
        if (first == 0) {
            ::setsid();
            pid_t second = ::fork();
            if (second < 0) {
                ::_exit(127);
            }
            if (second > 0) {
                ::_exit(0);
            }
            if (!workingDir.empty()) {
                if (::chdir(workingDir.c_str()) != 0) {
                    ::_exit(127);
                }
            }
            int devnull = ::open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                ::dup2(devnull, 0);
                ::dup2(devnull, 1);
                ::dup2(devnull, 2);
                if (devnull > 2) {
                    ::close(devnull);
                }
            }
            ::execvp(argv[0], argv.data());
            ::_exit(127);
        }
        int status = 0;
        while (::waitpid(first, &status, 0) < 0 && errno == EINTR) {
        }
        if (outPid != nullptr) {
            *outPid = first;
        }
        return true;
    }
}
