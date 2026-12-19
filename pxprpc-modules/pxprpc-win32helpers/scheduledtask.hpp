#pragma once
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <taskschd.h>
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>
#include <cstdio>
#include <string>

#include "codec.hpp"

namespace pxprpc_win32helpers{
    using pxprpc::NamedFunctionPPImpl1;
    using pxprpc_rtbridge_host::resolveTS;
    using pxprpc_rtbridge_host::rejectTS;

    //Task Scheduler COM GUIDs, defined locally so no extra import library
    //symbols are needed on MinGW.
    //{0F87369F-A4E5-4CFC-BD3E-73E6154572DD}
    const GUID CLSID_PxTaskScheduler = {0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
    //{2FABA4C7-4DA9-4013-9697-20CC3FD40F85}
    const GUID IID_PxTaskService = {0x2faba4c7, 0x4da9, 0x4013, {0x96, 0x97, 0x20, 0xcc, 0x3f, 0xd4, 0x0f, 0x85}};

    std::string hresultString(HRESULT hr){
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "0x%08lX", (unsigned long)hr);
        return std::string(buffer);
    }

    std::string takeBstr(BSTR value){
        if (value == nullptr) {
            return std::string();
        }
        std::string result = WcharToUtf8(std::wstring(value, SysStringLen(value)));
        SysFreeString(value);
        return result;
    }

    //Task Scheduler DATE: days since 1899-12-30. Returns Unix epoch milliseconds,
    //0 when the time is unset.
    int64_t taskDateToUnixMs(DATE date){
        if (date <= 25569.0) {
            return 0;
        }
        return (int64_t)((date - 25569.0) * 86400000.0 + 0.5);
    }

    ITaskService *createTaskService(std::string &error){
        ITaskService *service = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_PxTaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
            IID_PxTaskService, (void **)&service);
        if (FAILED(hr)) {
            error = "CoCreateInstance(TaskScheduler) failed: " + hresultString(hr);
            return nullptr;
        }
        VARIANT empty;
        VariantInit(&empty);
        hr = service->Connect(empty, empty, empty, empty);
        if (FAILED(hr)) {
            service->Release();
            error = "ITaskService::Connect failed: " + hresultString(hr);
            return nullptr;
        }
        return service;
    }

    ITaskFolder *openRootTaskFolder(ITaskService *service, std::string &error){
        ITaskFolder *folder = nullptr;
        BSTR rootPath = SysAllocString(L"\\");
        HRESULT hr = service->GetFolder(rootPath, &folder);
        SysFreeString(rootPath);
        if (FAILED(hr)) {
            error = "ITaskService::GetFolder failed: " + hresultString(hr);
            return nullptr;
        }
        return folder;
    }

    std::string registerScheduledTask(const std::wstring &name, const std::wstring &xml,
        TASK_LOGON_TYPE logonType, const std::wstring &user, const std::wstring &password){
        std::string error;
        ITaskService *service = createTaskService(error);
        if (service == nullptr) {
            return error;
        }
        ITaskFolder *folder = openRootTaskFolder(service, error);
        if (folder == nullptr) {
            service->Release();
            return error;
        }
        BSTR taskName = SysAllocString(name.c_str());
        BSTR taskXml = SysAllocString(xml.c_str());
        VARIANT userVar;
        VariantInit(&userVar);
        if (!user.empty()) {
            userVar.vt = VT_BSTR;
            userVar.bstrVal = SysAllocString(user.c_str());
        }
        VARIANT passwordVar;
        VariantInit(&passwordVar);
        if (!password.empty()) {
            passwordVar.vt = VT_BSTR;
            passwordVar.bstrVal = SysAllocString(password.c_str());
        }
        VARIANT empty;
        VariantInit(&empty);
        IRegisteredTask *task = nullptr;
        HRESULT hr = folder->RegisterTask(taskName, taskXml, TASK_CREATE_OR_UPDATE,
            userVar, passwordVar, logonType, empty, &task);
        SysFreeString(taskName);
        SysFreeString(taskXml);
        VariantClear(&userVar);
        VariantClear(&passwordVar);
        if (task != nullptr) {
            task->Release();
        }
        folder->Release();
        service->Release();
        if (FAILED(hr)) {
            return "ITaskFolder::RegisterTask failed: " + hresultString(hr);
        }
        return std::string();
    }

    struct ScheduledTaskInfo{
        int32_t exists = 0;
        std::string name;
        std::string path;
        int32_t state = 0;
        int32_t enabled = 0;
        int64_t lastRunTime = 0;
        int64_t nextRunTime = 0;
        int32_t lastTaskResult = 0;
        std::string xml;
    };

    bool queryScheduledTask(const std::wstring &name, ScheduledTaskInfo &info, std::string &error){
        ITaskService *service = createTaskService(error);
        if (service == nullptr) {
            return false;
        }
        ITaskFolder *folder = openRootTaskFolder(service, error);
        if (folder == nullptr) {
            service->Release();
            return false;
        }
        BSTR taskName = SysAllocString(name.c_str());
        IRegisteredTask *task = nullptr;
        HRESULT hr = folder->GetTask(taskName, &task);
        SysFreeString(taskName);
        folder->Release();
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
            service->Release();
            info.exists = 0;
            return true;
        }
        if (FAILED(hr)) {
            service->Release();
            error = "ITaskFolder::GetTask failed: " + hresultString(hr);
            return false;
        }
        info.exists = 1;
        BSTR value = nullptr;
        if (SUCCEEDED(task->get_Name(&value))) {
            info.name = takeBstr(value);
        }
        value = nullptr;
        if (SUCCEEDED(task->get_Path(&value))) {
            info.path = takeBstr(value);
        }
        value = nullptr;
        TASK_STATE state = TASK_STATE_UNKNOWN;
        if (SUCCEEDED(task->get_State(&state))) {
            info.state = (int32_t)state;
        }
        VARIANT_BOOL enabled = VARIANT_FALSE;
        if (SUCCEEDED(task->get_Enabled(&enabled))) {
            info.enabled = enabled != VARIANT_FALSE ? 1 : 0;
        }
        DATE date = 0;
        if (SUCCEEDED(task->get_LastRunTime(&date))) {
            info.lastRunTime = taskDateToUnixMs(date);
        }
        date = 0;
        if (SUCCEEDED(task->get_NextRunTime(&date))) {
            info.nextRunTime = taskDateToUnixMs(date);
        }
        LONG result = 0;
        if (SUCCEEDED(task->get_LastTaskResult(&result))) {
            info.lastTaskResult = (int32_t)result;
        }
        if (SUCCEEDED(task->get_Xml(&value))) {
            info.xml = takeBstr(value);
        }
        task->Release();
        service->Release();
        return true;
    }

    bool parseLogonType(const std::string &value, TASK_LOGON_TYPE &logonType){
        if (value == "interactive") {
            logonType = TASK_LOGON_INTERACTIVE_TOKEN;
        } else if (value == "password") {
            logonType = TASK_LOGON_PASSWORD;
        } else if (value == "s4u") {
            logonType = TASK_LOGON_S4U;
        } else if (value == "serviceAccount") {
            logonType = TASK_LOGON_SERVICE_ACCOUNT;
        } else {
            return false;
        }
        return true;
    }

    void setScheduledTaskRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto name = Utf8ToWchar(para->nextString());
        auto xml = Utf8ToWchar(para->nextString());
        std::string logonTypeStr = para->nextString();
        auto user = Utf8ToWchar(para->nextString());
        auto password = Utf8ToWchar(para->nextString());
        TASK_LOGON_TYPE logonType;
        if (!parseLogonType(logonTypeStr, logonType)) {
            ret->reject("Unknown logon type: " + logonTypeStr);
            return;
        }
        if (logonType == TASK_LOGON_INTERACTIVE_TOKEN) {
            user.clear();
            password.clear();
        }
        //COM calls may block, keep them off the shared loop thread.
        pxprpc_rtbridge_host::threadPoolRun([name, xml, logonType, user, password, ret]()->void {
            HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(coInit) && coInit != RPC_E_CHANGED_MODE) {
                rejectTS(ret, "CoInitializeEx failed: " + hresultString(coInit));
                return;
            }
            std::string error = registerScheduledTask(name, xml, logonType, user, password);
            if (SUCCEEDED(coInit)) {
                CoUninitialize();
            }
            if (error.empty()) {
                resolveTS(ret);
            } else {
                rejectTS(ret, error);
            }
        });
    }

    void getScheduledTaskRpc(NamedFunctionPPImpl1::Parameter *para, NamedFunctionPPImpl1::AsyncReturn *ret){
        auto name = Utf8ToWchar(para->nextString());
        pxprpc_rtbridge_host::threadPoolRun([name, ret]()->void {
            HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(coInit) && coInit != RPC_E_CHANGED_MODE) {
                rejectTS(ret, "CoInitializeEx failed: " + hresultString(coInit));
                return;
            }
            ScheduledTaskInfo info;
            std::string error;
            bool ok = queryScheduledTask(name, info, error);
            if (SUCCEEDED(coInit)) {
                CoUninitialize();
            }
            if (!ok) {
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
            ser->putString(info.xml);
            resolveTS(ret, ser);
        });
    }

    void registerScheduledTaskFunctions(){
        pxprpc::defaultFuncMap.add(
            (new NamedFunctionPPImpl1())->init("pxprpc_win32helpers.SetScheduledTask", setScheduledTaskRpc)
        ).add(
            (new NamedFunctionPPImpl1())->init("pxprpc_win32helpers.GetScheduledTask", getScheduledTaskRpc)
        );
    }
}
