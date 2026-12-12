
#pragma once

extern "C"{
#include "pxprpc.h"
#include "pxprpc_rtbridge.h"
#include "uv.h"
#include <pxprpc_pipe.h>
#include <quickjs.h>
#include <tjs.h>
}



#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
#include <pxprpc_rtbridge_host.hpp>
#include <pxprpc_rtbridge_base/init.hpp>
#include <atomic>
#include <cstdio>
#include <vector>
#include <set>




namespace pxprpc_txikijs{
    
    int inited=0;

    //All objects put into TjsRuntimeWrap::objStore derive from this class, so an
    //index coming from JS can be validated (range and type) before it is cast to
    //the expected handle type.
    struct PxpStoreObject: public pxprpc::PxpObject{
        enum Kind:int8_t{
            kindSslClient,
            kindSslServer,
            kindWidccRuntime,
            kindWidccModule,
            kindWidccSymbol
        };
        Kind kind;
        explicit PxpStoreObject(Kind kind):kind(kind){}
    };

    class TjsRuntimeWrap;

    using AsyncReturn=pxprpc::NamedFunctionPPImpl1::AsyncReturn;

    namespace __widccjitBinding{
        static JSValue widccjitFunc2026(JSContext *ctx,JSValue this_val, int argc, JSValue *argv);
        static void init();
    }

    namespace __embedtlsBinding{
        static JSValue embedtlsSslFunc2026(JSContext *ctx,JSValue this_val, int argc, JSValue *argv);
        static void init();
    }

    namespace __embedtlsRpc{
        static void init();
    }

    namespace __pxprpc4tjs{
        static const JSClassDef classDef={
            .class_name="__pxprpc4tjs__",
            .gc_mark=[](JSRuntime *rt, JSValueConst val,
                           JS_MarkFunc *mark_func)-> void {}
        };

        static JSValue pipeConnect(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue ioSend(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue ioReceive(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue ioClose(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue accessMemory(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue ioReceiveBlock(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) ;
        static JSValue freeObjStore(JSContext *ctx,JSValue this_val,int argc,JSValue *argv);
        
        static const JSCFunctionListEntry props[] = {
            {
                "pipeConnect", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 1, JS_CFUNC_generic, { .generic = pipeConnect } }        
                }
            },
            {
                "ioSend", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 2, JS_CFUNC_generic, { .generic = ioSend } }        
                }
            },
            {
                "ioReceive", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 2, JS_CFUNC_generic, { .generic = ioReceive } }        
                }
            },
            {
                "ioClose", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 1, JS_CFUNC_generic, { .generic = ioClose } }        
                }
            },
            {
                "accessMemory", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 2, JS_CFUNC_generic, { .generic = accessMemory } }        
                }
            },
            {
                "ioReceiveBlock", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 1, JS_CFUNC_generic, { .generic = ioReceiveBlock } }        
                }
            },{
                "freeObjStore", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 1, JS_CFUNC_generic, { .generic = freeObjStore } } 
                }
            },{
                //nargs is the number of arguments quickjs pads with undefined, so it
                //must cover the largest argv index used by the dispatching lambda.
                "embedtlsSslFunc2026", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 3, JS_CFUNC_generic, { .generic = __embedtlsBinding::embedtlsSslFunc2026 } }        
                }
            },{
                "widccjitFunc2026", JS_PROP_C_W_E, JS_DEF_CFUNC, 0, {                                            
                    .func = { 6, JS_CFUNC_generic, { .generic = __widccjitBinding::widccjitFunc2026 } }        
                }
            },
        };
        void bindRpcBridge(JSContext *ctx,void *opaque){
            JSClassID classId=0;
            JS_NewClassID(JS_GetRuntime(ctx),&classId);
            JS_NewClass(JS_GetRuntime(ctx),classId,&classDef);
            auto inst = JS_NewObjectClass(ctx,classId);
            JS_SetPropertyFunctionList(ctx,inst,props,sizeof(props)/sizeof(props[0]));
            JSValue gobj=JS_GetGlobalObject(ctx);
            JS_DefinePropertyValueStr(ctx, gobj, "__pxprpc4tjs__", inst, JS_PROP_C_W_E);
            JS_FreeValue(ctx,gobj);
            JS_SetOpaque(inst, opaque);
        }
    }

    class TjsRuntimeWrap{
        public:

        //Guarded by rtMutex: the runtime is created and freed on the JS thread,
        //while TJS_Stop may be called from the host thread.
        TJSRuntime *rt=nullptr;
        uv_mutex_t rtMutex;
        uv_mutex_t jobsMutex;
        std::vector<std::function<void()> *> jobs;
        //Guarded by jobsMutex. Set before the JS loop is closed so that
        //postRunnable never wakes a released uv loop.
        bool jobsClosed=false;
        uv_async_t asyncReq;
        JSValue jsonevent=JS_UNDEFINED;
        std::atomic<int32_t> refCount{1};
        //Only touched by the JS thread, and handed over to the host thread on shutdown.
        std::set<struct pxprpc_abstract_io *> openedConn;
        std::vector<pxprpc::PxpObject *> objStore;
        std::vector<int32_t> freeObjStore;
        
        TjsRuntimeWrap(){
            uv_mutex_init(&jobsMutex);
            uv_mutex_init(&rtMutex);
        }
        //done is called on the JS thread with nullptr on success, or with an
        //error message when the runtime could not be created.
        void init(std::function<void(const char *err)> done){
            asyncReq.data=this;            
            pxprpc_rtbridge_host::runInNewThread([this,done]()->void {
                this->addRef();
                auto rt1=TJS_NewRuntime();
                if(rt1==nullptr){
                    this->freeRef();
                    done("TJS_NewRuntime failed");
                    return;
                }
                uv_mutex_lock(&rtMutex);
                this->rt=rt1;
                uv_mutex_unlock(&rtMutex);
                auto ctx=TJS_GetJSContext(rt1);
                __pxprpc4tjs::bindRpcBridge(ctx,this);
                bool asyncInited=true;
                if(uv_async_init(TJS_GetLoop(rt1),&this->asyncReq,[](uv_async_t *req)->void {
                    auto this2=reinterpret_cast<TjsRuntimeWrap *>(req->data);
                    this2->runPendingJobs();
                })<0){
                    //Without the wakeup handle no job can be delivered safely.
                    fprintf(stderr,"pxprpc_txikijs: uv_async_init failed.\n");
                    asyncInited=false;
                    uv_mutex_lock(&jobsMutex);
                    jobsClosed=true;
                    uv_mutex_unlock(&jobsMutex);
                }
                done(nullptr);
                TJS_Run(rt1);
                //Stop accepting jobs, then drain the queue while the JS context is
                //still alive, so pending callbacks can release their references.
                uv_mutex_lock(&jobsMutex);
                jobsClosed=true;
                uv_mutex_unlock(&jobsMutex);
                runPendingJobs();
                if(asyncInited){
                    uv_close(reinterpret_cast<uv_handle_t *>(&this->asyncReq),[](uv_handle_t *req)-> void {});
                }
                for(int i1=0;i1<5;i1++){
                    uv_run(TJS_GetLoop(rt1),UV_RUN_ONCE);
                }
                //openedConn is only touched by this thread, so hand it over to the
                //host thread which owns the io instead of closing them here.
                std::set<struct pxprpc_abstract_io *> conns;
                conns.swap(this->openedConn);
                if(!conns.empty()){
                    pxprpc_rtbridge_host::postRunnable([conns]()->void {
                        for(auto it : conns){
                            pxprpc_rtbridge_io_close(it);
                        }
                    });
                }
                uv_mutex_lock(&rtMutex);
                this->rt=nullptr;
                uv_mutex_unlock(&rtMutex);
                TJS_FreeRuntime(rt1);
                this->freeRef();
            });
        }
        TJSRuntime *lockedRt(){
            uv_mutex_lock(&rtMutex);
            auto r=this->rt;
            uv_mutex_unlock(&rtMutex);
            return r;
        }
        //Returns an empty string on success, or the JS error/exception message.
        std::string runJs(const std::string &jsCode){
            auto rt1=this->lockedRt();
            if(rt1==nullptr)return "runtime is not running";
            auto ctx=TJS_GetJSContext(rt1);
            JSValue jv=JS_Eval(ctx,jsCode.c_str(),jsCode.length(),"<annomous>",JS_EVAL_TYPE_GLOBAL);
            std::string err;
            if(JS_IsException(jv)){
                auto exc=JS_GetException(ctx);
                auto cs=JS_ToCString(ctx,exc);
                if(cs!=nullptr){
                    err=cs;
                    JS_FreeCString(ctx,cs);
                }else{
                    err="unknown JS exception";
                    JS_FreeValue(ctx,JS_GetException(ctx));
                }
                JS_FreeValue(ctx,exc);
            }
            JS_FreeValue(ctx,jv);
            return err;
        }
        void runPendingJobs(){
            uv_mutex_lock(&jobsMutex);
            auto queueCopy=this->jobs;
            this->jobs.clear();
            uv_mutex_unlock(&jobsMutex);
            for(auto it : queueCopy){
                (*it)();
                delete it;
            }
        }
        //Returns false when the runtime no longer accepts jobs, the callback is
        //then dropped without being called.
        bool postRunnable(std::function<void()> cb){
            uv_mutex_lock(&jobsMutex);
            if(jobsClosed){
                uv_mutex_unlock(&jobsMutex);
                return false;
            }
            jobs.push_back(new decltype(cb)(cb));
            //Do it under the lock so that the shutdown path can never close the
            //handle while a wakeup is being sent.
            uv_async_send(&asyncReq);
            uv_mutex_unlock(&jobsMutex);
            return true;
        }
        virtual void deinitAndDelete(){
            //TJS_Stop only wakes the loop up and returns immediately, so holding
            //rtMutex here can not block on the JS thread.
            uv_mutex_lock(&rtMutex);
            auto rt1=this->rt;
            if(rt1!=nullptr){
                TJS_Stop(rt1);
            }
            uv_mutex_unlock(&rtMutex);
            //Don't touch any member after freeRef, it may delete this object.
            this->freeRef();
        }
        virtual ~TjsRuntimeWrap(){
            uv_mutex_destroy(&jobsMutex);
            uv_mutex_destroy(&rtMutex);
        }
        virtual void addRef(){
            refCount.fetch_add(1);
        }
        virtual void freeRef(){
            if(refCount.fetch_sub(1)==1){
                delete this;
            }
        }
        virtual int32_t saveObject(pxprpc::PxpObject *obj){
            if(!freeObjStore.empty()){
                int32_t slot=freeObjStore.back();
                freeObjStore.pop_back();
                objStore[slot]=obj;
                return slot;
            }else{
                objStore.push_back(obj);
                return objStore.size()-1;
            }
        }
        virtual void freeObject(int32_t index){
            if(index<0||(size_t)index>=objStore.size())return;
            if(objStore[index]==nullptr)return;
            delete objStore[index];
            objStore[index]=nullptr;
            freeObjStore.push_back(index);
        }
    };

    //Validates an index coming from JS (range, empty slot and object type) before
    //casting the stored object to T.
    template<typename T>
    static T *objStoreAt(TjsRuntimeWrap *wrap,int32_t index,PxpStoreObject::Kind kind){
        if(wrap==nullptr||index<0||(size_t)index>=(size_t)wrap->objStore.size())return nullptr;
        auto obj=wrap->objStore[index];
        if(obj==nullptr)return nullptr;
        auto base=static_cast<PxpStoreObject *>(obj);
        if(base->kind!=kind)return nullptr;
        return static_cast<T *>(base);
    }

    static TjsRuntimeWrap *getThisWrap(JSValueConst this_val){
        if(JS_IsUndefined(this_val))return nullptr;
        auto classId=JS_GetClassID(this_val);
        if(classId==JS_INVALID_CLASS_ID)return nullptr;
        return static_cast<TjsRuntimeWrap *>(JS_GetOpaque(this_val,classId));
    }


    class TjsRuntimeWrapAsyncFree: public pxprpc::PxpObject{
        public:
        TjsRuntimeWrap *p;
        TjsRuntimeWrapAsyncFree(){
            p=new TjsRuntimeWrap();
        }
        virtual ~TjsRuntimeWrapAsyncFree(){
            p->deinitAndDelete();
        }
    };

    namespace __pxprpc4tjs{
        static const char *invalidReceiverMsg="invalid __pxprpc4tjs__ receiver";
        static JSValue pipeConnect(JSContext *ctx, JSValue this_val, int argc, JSValue *argv){
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr){
                return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            }
            auto name=JS_ToCString(ctx, argv[0]);
            if(name==nullptr)return JS_EXCEPTION;
            auto r=pxprpc_rtbridge_pipe_connect(name);
            JS_FreeCString(ctx, name);
            if(r!=nullptr){
                thisWrap->openedConn.insert(r);
            }
            return JS_NewBigInt64(ctx, reinterpret_cast<int64_t>(r));
        }
        static JSValue ioSend(JSContext *ctx, JSValue this_val, int argc, JSValue *argv){
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr){
                return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            }
            int64_t i64=0;
            if(JS_ToBigInt64(ctx, &i64, argv[0])<0)return JS_EXCEPTION;
            auto io1=reinterpret_cast<struct pxprpc_abstract_io *>(i64);
            struct pxprpc_buffer_part buf;
            size_t size=0;
            //Throws a TypeError when argv[1] is not an ArrayBuffer.
            buf.bytes.base=reinterpret_cast<void *>(JS_GetArrayBuffer(ctx, &size,argv[1]));
            if(buf.bytes.base==nullptr)return JS_EXCEPTION;
            buf.bytes.length=size;
            buf.next_part=nullptr;
            const char *err=pxprpc_rtbridge_bsend(io1,&buf);
            if(err==nullptr){
                return JS_UNDEFINED;
            }else{
                return JS_NewString(ctx,err);
            }
        }
        static JSValue ioReceive(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) {
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr){
                return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            }
            int64_t i64=0;
            if(JS_ToBigInt64(ctx, &i64, argv[0])<0)return JS_EXCEPTION;
            auto io1=reinterpret_cast<struct pxprpc_abstract_io *>(i64);
            thisWrap->addRef();
            auto jsCb=JS_DupValue(ctx,argv[1]);
            pxprpc_rtbridge_host::postRunnable([thisWrap,io1,jsCb,ctx]()->void {
                pxprpc::iopp::receive(io1,
                [thisWrap,jsCb,ctx](const char *err,std::tuple<int32_t,void *> buf,std::function<void()> freebuf)-> void {
                    auto job=[thisWrap,buf,freebuf,ctx,jsCb,err]()-> void {
                        if(err!=nullptr){
                            auto errStr=JS_NewString(ctx, err);
                            auto callRet=JS_Call(ctx,jsCb,JS_UNDEFINED,1,&errStr);
                            JS_FreeValue(ctx,errStr);
                            if(JS_IsException(callRet))JS_FreeValue(ctx,JS_GetException(ctx));
                            JS_FreeValue(ctx,callRet);
                        }else{
                            auto reJs=JS_NewArrayBufferCopy(ctx,reinterpret_cast<uint8_t *>(std::get<1>(buf)),std::get<0>(buf));
                            pxprpc_rtbridge_host::postRunnable(freebuf);
                            auto callRet=JS_Call(ctx,jsCb,JS_UNDEFINED,1,&reJs);
                            JS_FreeValue(ctx,reJs);
                            if(JS_IsException(callRet))JS_FreeValue(ctx,JS_GetException(ctx));
                            JS_FreeValue(ctx,callRet);
                        }
                        JS_FreeValue(ctx,jsCb);
                        thisWrap->freeRef();
                    };
                    if(!thisWrap->postRunnable(job)){
                        //The runtime is gone, the JS value must not be touched anymore.
                        pxprpc_rtbridge_host::postRunnable(freebuf);
                        thisWrap->freeRef();
                    }
                });
            });
            return JS_UNDEFINED;
        }
        static JSValue ioClose(JSContext *ctx, JSValue this_val, int argc, JSValue *argv) {
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr)return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            int64_t i64=0;
            if(JS_ToBigInt64(ctx, &i64, argv[0])<0)return JS_EXCEPTION;
            auto io1=reinterpret_cast<struct pxprpc_abstract_io *>(i64);
            if(io1==nullptr)return JS_UNDEFINED;
            thisWrap->openedConn.erase(io1);
            pxprpc_rtbridge_io_close(io1);
            return JS_UNDEFINED;
        }
        static JSValue accessMemory(JSContext *ctx, JSValue this_val, int argc, JSValue *argv){
            int64_t base=0;
            int32_t len=0;
            if(JS_ToBigInt64(ctx,&base,argv[0])<0)return JS_EXCEPTION;
            if(JS_ToInt32(ctx, &len, argv[1])<0)return JS_EXCEPTION;
            if(base==0||len<0)return JS_ThrowTypeError(ctx,"invalid memory range");
            return JS_NewArrayBuffer(ctx, reinterpret_cast<uint8_t*>(base), len, len,
                 [](JSRuntime *rt, void *opaque, void *ptr, size_t size)-> void * {return nullptr;}, nullptr, true);
        }
        static JSValue ioReceiveBlock(JSContext *ctx, JSValue this_val, int argc, JSValue *argv){
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr){
                return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            }
            int64_t i64=0;
            if(JS_ToBigInt64(ctx, &i64, argv[0])<0)return JS_EXCEPTION;
            auto io1=reinterpret_cast<struct pxprpc_abstract_io *>(i64);
            struct pxprpc_bytes buffer;
            buffer.base=nullptr;
            buffer.length=0;
            //This call blocks until the data or the error is available, so it does
            //not need to keep the wrap alive.
            const char *err=pxprpc_rtbridge_brecv(io1,&buffer);
            if(err!=nullptr){
                return JS_NewString(ctx,err);
            }else{
                auto jsBuffer=JS_NewArrayBufferCopy(ctx,(const uint8_t *)(buffer.base),buffer.length);
                //buf_free belongs to the thread which owns the io.
                pxprpc_rtbridge_host::postRunnable([io1,base=buffer.base]()->void {
                    io1->buf_free(base);
                });
                return jsBuffer;
            }
        }
        static JSValue freeObjStore(JSContext *ctx, JSValue this_val, int argc, JSValue *argv){
            auto thisWrap=getThisWrap(this_val);
            if(thisWrap==nullptr)return JS_ThrowTypeError(ctx,"%s",invalidReceiverMsg);
            int32_t i=-1;
            //freeObject ignores out of range indexes.
            if(JS_ToInt32(ctx,&i,argv[0])<0)return JS_EXCEPTION;
            thisWrap->freeObject(i);
            return JS_UNDEFINED;
        }
    }

    void SetTjsStartupDir(const std::string &startupDir){
        TJS_SetTjsStartupDir(startupDir.c_str());
    }
    
    void init(){
        if(inited)return;
        pxprpc::defaultFuncMap.add(
            (new pxprpc::NamedFunctionPPImpl1())
                ->init("pxprpc_txikijs.NewRuntime", [](pxprpc::NamedFunctionPPImpl1::Parameter *para, AsyncReturn *ret) -> void {
                auto argc=para->nextInt();
                std::vector<std::string> args;
                for(int i1=0;i1<argc;i1++){
                    args.push_back(para->nextString());
                }
                auto r=new TjsRuntimeWrapAsyncFree();
                r->p->init([ret,r](const char *err)->void {
                    if(err==nullptr){
                        pxprpc_rtbridge_host::resolveTS(ret,r);
                    }else{
                        //Called on the JS thread. The object has to be released on
                        //the host thread because it owns the pxprpc reference.
                        pxprpc_rtbridge_host::rejectTS(ret,err);
                        pxprpc_rtbridge_host::postRunnable([r]()->void {
                            delete r;
                        });
                    }
                });
            })
        ).add(
            (new pxprpc::NamedFunctionPPImpl1())
                ->init("pxprpc_txikijs.RunJs", [](pxprpc::NamedFunctionPPImpl1::Parameter *para, AsyncReturn *ret) -> void {
                auto tjs=static_cast<TjsRuntimeWrapAsyncFree *>(para->nextObject());
                auto jsCode=para->nextString();
                if(tjs==nullptr){
                    ret->reject("Invalid runtime object.");
                    return;
                }
                //The handle itself may be freed by the client while the job is
                //waiting in the queue, so hold the wrap instead.
                auto p=tjs->p;
                p->addRef();
                if(!p->postRunnable([p,jsCode,ret]()-> void {
                    auto err=p->runJs(jsCode);
                    if(err.empty()){
                        pxprpc_rtbridge_host::resolveTS(ret);
                    }else{
                        pxprpc_rtbridge_host::rejectTS(ret,err);
                    }
                    p->freeRef();
                })){
                    p->freeRef();
                    ret->reject("JS runtime is stopped.");
                }
            })
        ).add(
            (new pxprpc::NamedFunctionPPImpl1())
                ->init("pxprpc_txikijs.SetStartupDir", [](pxprpc::NamedFunctionPPImpl1::Parameter *para, AsyncReturn *ret) -> void {
                auto startupDir=para->nextString();
                SetTjsStartupDir(startupDir);
                ret->resolve();
            })
        );
        __widccjitBinding::init();
        __embedtlsBinding::init();
        __embedtlsRpc::init();
        inited=1;
    }
}

#include <pxprpc-txikijs/widccjit.hpp>
#include <pxprpc-txikijs/mbedtls.hpp>
#include <pxprpc-txikijs/mbedtls4rpc.hpp>