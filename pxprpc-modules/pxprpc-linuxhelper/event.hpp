#pragma once
#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <functional>
#include <mutex>
#include <set>
#include <vector>

namespace pxprpc_linuxhelper{
    //Same event channel layout as pxprpc_win32helpers: a source is a pending
    //EventDispatcher call, data is pushed as one resolved Serializer.
    std::set<pxprpc::EventDispatcher *> keyboardHookSources;
    std::set<pxprpc::EventDispatcher *> mouseHookSources;
    std::set<pxprpc::EventDispatcher *> hotkeySources;

    std::mutex eventSourcesLock;

    struct EventSourcesGuard{
        std::lock_guard<std::mutex> guard;
        EventSourcesGuard():guard(eventSourcesLock){}
    };

    void addEventSource(std::set<pxprpc::EventDispatcher *> &sources, pxprpc::EventDispatcher *dispatcher){
        dispatcher->ondelete = [&sources](pxprpc::NamedFunctionPPImpl1 *self)->void {
            EventSourcesGuard guard;
            sources.erase(static_cast<pxprpc::EventDispatcher *>(self));
        };
        EventSourcesGuard guard;
        sources.insert(dispatcher);
    }

    //Events are dropped when nobody is waiting on the dispatcher.
    void emitEvent(std::set<pxprpc::EventDispatcher *> &sources, const std::function<void(pxprpc::Serializer *)> &fill){
        std::vector<pxprpc::EventDispatcher *> targets;
        {
            EventSourcesGuard guard;
            targets.assign(sources.begin(), sources.end());
        }
        for (auto dispatcher : targets) {
            if (dispatcher->pendingReturn == nullptr) {
                continue;
            }
            auto ser = new pxprpc::Serializer();
            ser->prepareSerializing(32);
            fill(ser);
            dispatcher->pendingReturn->resolve(ser);
        }
    }
}
