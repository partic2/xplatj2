#pragma once
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>

#include <string>
#include <utility>
#include <vector>

#include "codec.hpp"

namespace pxprpc_linuxhelper{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    struct DialogFilterEntry{
        std::string description;
        //Patterns already joined with spaces, e.g. "*.png *.jpg".
        std::string patterns;
    };

    //Accepts "Description|*.ext;*.ext2|Description2|*.ext3", the same format
    //the Win32 helpers use.
    std::vector<DialogFilterEntry> ParseDialogFilter(const std::string &filter){
        std::vector<std::string> parts;
        std::string current;
        for (auto c : filter) {
            if (c == '|') {
                parts.push_back(current);
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        parts.push_back(current);
        std::vector<DialogFilterEntry> result;
        for (size_t i = 0; i + 1 < parts.size(); i += 2) {
            DialogFilterEntry entry;
            entry.description = TrimString(parts[i]);
            std::string patternSource = parts[i + 1];
            std::string pattern;
            for (auto c : patternSource) {
                if (c == ';') {
                    if (!pattern.empty()) {
                        if (!entry.patterns.empty()) {
                            entry.patterns.push_back(' ');
                        }
                        entry.patterns += pattern;
                        pattern.clear();
                    }
                } else {
                    pattern.push_back(c);
                }
            }
            if (!pattern.empty()) {
                if (!entry.patterns.empty()) {
                    entry.patterns.push_back(' ');
                }
                entry.patterns += pattern;
            }
            if (entry.patterns.empty()) {
                continue;
            }
            if (entry.description.empty()) {
                entry.description = entry.patterns;
            }
            result.push_back(entry);
        }
        return result;
    }

    std::string EnsureDirPrefix(const std::string &path){
        if (path.empty()) {
            return path;
        }
        if (path.back() == '/') {
            return path;
        }
        return path + "/";
    }

    //Returns the selected path, empty string when the user cancelled.
    void openFileDialogRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string title = para->nextString();
        std::string filter = para->nextString();
        std::string initialDir = para->nextString();
        pxprpc_rtbridge_host::runInNewThread([title, filter, initialDir, ret]()->void {
            auto entries = ParseDialogFilter(filter);
            std::string zenity = FindInPath("zenity");
            std::string kdialog = FindInPath("kdialog");
            std::vector<std::string> args;
            if (!zenity.empty()) {
                args.push_back(zenity);
                args.push_back("--file-selection");
                if (!title.empty()) {
                    args.push_back("--title");
                    args.push_back(title);
                }
                if (!initialDir.empty()) {
                    args.push_back("--filename");
                    args.push_back(EnsureDirPrefix(initialDir));
                }
                for (auto &entry : entries) {
                    args.push_back("--file-filter");
                    args.push_back(entry.description + " | " + entry.patterns);
                }
            } else if (!kdialog.empty()) {
                args.push_back(kdialog);
                if (!title.empty()) {
                    args.push_back("--title");
                    args.push_back(title);
                }
                args.push_back("--getopenfilename");
                args.push_back(initialDir.empty() ? std::string(".") : initialDir);
                for (auto &entry : entries) {
                    args.push_back(entry.description + " (" + entry.patterns + ")");
                }
            } else {
                rejectTS(ret, "No file dialog tool found (zenity or kdialog)");
                return;
            }
            auto result = RunCommandCapture(args);
            if (!result.started) {
                rejectTS(ret, result.error);
                return;
            }
            if (result.exitCode != 0) {
                //zenity and kdialog both exit with 1 when the user cancels.
                if (result.exitCode == 1) {
                    resolveTS(ret, std::string(""));
                } else {
                    rejectTS(ret, "File dialog failed with exit code " + std::to_string(result.exitCode));
                }
                return;
            }
            resolveTS(ret, TrimString(result.output));
        });
    }

    void saveFileDialogRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        std::string title = para->nextString();
        std::string filter = para->nextString();
        std::string initialDir = para->nextString();
        std::string defaultName = para->nextString();
        pxprpc_rtbridge_host::runInNewThread([title, filter, initialDir, defaultName, ret]()->void {
            auto entries = ParseDialogFilter(filter);
            std::string zenity = FindInPath("zenity");
            std::string kdialog = FindInPath("kdialog");
            std::vector<std::string> args;
            if (!zenity.empty()) {
                args.push_back(zenity);
                args.push_back("--file-selection");
                args.push_back("--save");
                args.push_back("--confirm-overwrite");
                if (!title.empty()) {
                    args.push_back("--title");
                    args.push_back(title);
                }
                std::string filename = initialDir.empty() ? defaultName :
                    EnsureDirPrefix(initialDir) + defaultName;
                if (!filename.empty()) {
                    args.push_back("--filename");
                    args.push_back(filename);
                }
                for (auto &entry : entries) {
                    args.push_back("--file-filter");
                    args.push_back(entry.description + " | " + entry.patterns);
                }
            } else if (!kdialog.empty()) {
                args.push_back(kdialog);
                if (!title.empty()) {
                    args.push_back("--title");
                    args.push_back(title);
                }
                args.push_back("--getsavefilename");
                std::string filename = initialDir.empty() ? defaultName :
                    EnsureDirPrefix(initialDir) + defaultName;
                args.push_back(filename.empty() ? std::string(".") : filename);
                for (auto &entry : entries) {
                    args.push_back(entry.description + " (" + entry.patterns + ")");
                }
            } else {
                rejectTS(ret, "No file dialog tool found (zenity or kdialog)");
                return;
            }
            auto result = RunCommandCapture(args);
            if (!result.started) {
                rejectTS(ret, result.error);
                return;
            }
            if (result.exitCode != 0) {
                if (result.exitCode == 1) {
                    resolveTS(ret, std::string(""));
                } else {
                    rejectTS(ret, "File dialog failed with exit code " + std::to_string(result.exitCode));
                }
                return;
            }
            resolveTS(ret, TrimString(result.output));
        });
    }

    void registerDialogFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.OpenFileDialog", openFileDialogRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_linuxhelper.SaveFileDialog", saveFileDialogRpc)
        );
    }
}
