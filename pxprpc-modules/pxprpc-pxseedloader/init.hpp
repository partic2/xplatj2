
#pragma once




#include <pxprpc_pp.hpp>
#include <pxprpc_ext.hpp>
extern "C"{
    #include <pxprpc_pipe.h>
    #include <uv.h>
}
#include <pxprpc_rtbridge_host.hpp>
#include <pxprpc_rtbridge_base/init.hpp>
#include <pxprpc-txikijs/init.hpp>
#include <iostream>



namespace pxprpc_PxseedLoader{
    using string=std::string;
    using Parameter=pxprpc::NamedFunctionPPImpl1::Parameter;
    using AsyncReturn=pxprpc::NamedFunctionPPImpl1::AsyncReturn;

    bool inited=false;
    
    #ifdef __ANDROID__
    string androidDataDir("");
    int32_t androidApiVersion=0;
    uv_lib_t *libnodeso=nullptr;
    #endif

    //There may be multiple process use same pxseed-loader in same time, use tag to distinct these,Use pid if not set.
    //For example, On android ,there is a service process and an activity process. Use a valid filename character as process tag.
    string processTag("");

    string pxseedLoaderDataDir("");
    string pathPartSep="/";
    string hostFlags(" ");

    uv_sem_t exitRequested;

    void pxseedLoaderRequestExit(){
        uv_sem_post(&exitRequested);
    }
    void waitForPxseedLoaderExit(){
        uv_sem_wait(&exitRequested);
        uv_sem_post(&exitRequested);
    }

    //Start failures are reported asynchronously on the JS thread, remember the
    //result so an embedder can exit with a non-zero code after the exit request.
    int lastStartFailed=0;

    //Escape a path into a JS double quoted string literal.
    string jsStringLiteral(const string &s){
        string r("\"");
        for(size_t i=0;i<s.size();i++){
            unsigned char c=(unsigned char)s[i];
            switch(c){
                case '\\': r+="\\\\"; break;
                case '"': r+="\\\""; break;
                case '\n': r+="\\n"; break;
                case '\r': r+="\\r"; break;
                case '\t': r+="\\t"; break;
                default:
                    if(c<0x20){
                        char buf[8];
                        snprintf(buf,sizeof(buf),"\\u%04x",c);
                        r+=buf;
                    }else{
                        r+=(char)c;
                    }
            }
        }
        r+="\"";
        return r;
    }

    //NOTE:Will leak TJS Runtime, So only call once for one process.
    //When exitOnImportError is set, a failed entry import exits the process with
    //code 1 instead of leaving the embedder waiting for an exit request forever.
    void tjsstartWithScript(const string &jsAbsPath,bool exitOnImportError){
        std::cerr<<"[txikijs]:initializing."<<std::endl;
        pxprpc_txikijs::init();
        pxprpc_txikijs::SetTjsStartupDir(pxseedLoaderDataDir);
        string jsPathLiteral=jsStringLiteral(jsAbsPath);
        string jsCode="import("+jsPathLiteral+").catch(function(e){"
            "var msg=(e&&e.stack)||String(e);"
            "if(typeof console!=='undefined'){console.error('[txikijs]:failed to import '+("+jsPathLiteral+")+': '+msg);}";
        if(exitOnImportError){
            jsCode+="if(typeof tjs!=='undefined'&&tjs.exit){tjs.exit(1);}";
        }
        jsCode+="});undefined;";
        
        auto tjsWrap=new pxprpc_txikijs::TjsRuntimeWrap();
        tjsWrap->init([tjsWrap,jsAbsPath,jsCode](const char *err)->void {
            if(err!=nullptr){
                std::cerr<<"[txikijs]:initialize failed:"<<err<<std::endl;
                lastStartFailed=1;
                pxseedLoaderRequestExit();
                return;
            }
            std::cerr<<"[txikijs]:initialize done.importing '"<<jsAbsPath<<"'"<<std::endl;
            auto runErr=tjsWrap->runJs(jsCode);
            if(!runErr.empty()){
                std::cerr<<"[txikijs]:failed to import '"<<jsAbsPath<<"':"<<runErr<<std::endl;
                lastStartFailed=1;
                pxseedLoaderRequestExit();
            }
        });
    }

    void tjsstart(){
        tjsstartWithScript(pxseedLoaderDataDir+pathPartSep+"boot0.js",false);
    }

    pxprpc_rtbridge_host::TcpPxpRpcServer *pxprpcServer=nullptr;
    void initPxseedEnviron(){
        if(pxprpcServer==nullptr){
            auto port=2048;
            pxprpcServer=new pxprpc_rtbridge_host::TcpPxpRpcServer("127.0.0.1",2048);
            for(;port<20000;port+=2048){
                pxprpcServer->port=port;
                const char *err=pxprpcServer->start();
                if(err==nullptr)break;
            }
        }
    }

    void init(){
        if(inited)return;
        processTag=std::to_string(uv_os_getpid());
        uv_sem_init(&exitRequested, 0);       
        pxprpc::defaultFuncMap.add((new pxprpc::NamedFunctionPPImpl1())->init("pxprpc_PxseedLoader.tjsstart",
            [](Parameter* para,AsyncReturn* ret)->void {
                pxprpc_PxseedLoader::tjsstart();
				ret->resolve();
            })
        ).add((new pxprpc::NamedFunctionPPImpl1())->init("pxprpc_PxseedLoader.getLoaderInfo",
            [](Parameter* para,AsyncReturn* ret)->void {
                pxprpc::TableSerializer tab;
                tab.setColumnsInfo("sss",{"pxseedLoaderDataDir","processTag","hostFlags"});
                tab.addValue(pxseedLoaderDataDir)->addValue(processTag)->addValue(hostFlags);
				ret->resolve(tab.buildSer());
            })
        );

        #ifdef _WIN32
        hostFlags+="_WIN32 ";
        #endif

        #ifdef _WIN64
        hostFlags+="_WIN64 ";
        #endif

        #ifdef __linux__
        hostFlags+="__linux__ ";
        #endif

        #ifdef __ANDROID__
        hostFlags+="__ANDROID__ ";
        #endif 

        #ifdef __APPLE__
            hostFlags += "__APPLE__ ";
            #ifdef __MACH__
                hostFlags += "__MACH__ ";
            #endif
            #if TARGET_OS_IPHONE
                hostFlags += "__IOS__ ";
            #endif
        #endif

        #ifdef __ANDROID__
        pxprpc::defaultFuncMap.add(
            (new pxprpc::NamedFunctionPPImpl1())
                ->init("pxprpc_PxseedLoader.setAndroidInitInfo", [](Parameter *para, AsyncReturn *ret) -> void {
                //Must called by Java side to initialize android environment before other call.
                androidDataDir=para->nextString();
                androidApiVersion=para->nextInt();
                auto ptag=para->nextString();
                if(ptag.size()>0){
                    processTag=ptag;
                }
                pxseedLoaderDataDir=androidDataDir;
                //init stdout/stderr
                string stdoutFile(pxseedLoaderDataDir+pathPartSep+"stdout_"+processTag+".txt");
                string stderrFile(pxseedLoaderDataDir+pathPartSep+"stderr_"+processTag+".txt");
                FILE *fh=freopen(stdoutFile.c_str(),"w",stdout);
                if(fh==NULL){
                    //Error
                }else{
                    setvbuf(fh, NULL, _IONBF, 0);
                }
                fh=freopen(stderrFile.c_str(),"w",stderr);
                if(fh==NULL){
                    //Error
                }else{
                    setvbuf(fh, NULL, _IONBF, 0);
                }
                ret->resolve();
                initPxseedEnviron();
            })
        ).add(
            (new pxprpc::NamedFunctionPPImpl1())
                ->init("pxprpc_PxseedLoader.getAndroidInitInfo", [](Parameter *para, AsyncReturn *ret) -> void {
                auto ser=new pxprpc::Serializer();
                ser->prepareSerializing(64)->putString(androidDataDir)->putInt(androidApiVersion)->putString(processTag);
                ret->resolve(ser);
            })
        ).add((new pxprpc::NamedFunctionPPImpl1())->init("pxprpc_PxseedLoader.loadNodeJSAndroid",
        [](Parameter* para,AsyncReturn* ret)->void {
            int err=-1;
            if(libnodeso==nullptr){
                libnodeso=new uv_lib_t();
                err=uv_dlopen("libnode.so", libnodeso);
            }
            if(err!=0){
                ret->reject(uv_dlerror(libnodeso));
                return;
            }
            void (*nodejs__main)(int argc,const char *argv[]);
            err=uv_dlsym(libnodeso, "nodejs__main", reinterpret_cast<void **>(&nodejs__main));
            if(err!=0){
                ret->reject("nodejs__main not found in libnode.so");
                return;
            }
            std::string jsmain=pxseedLoaderDataDir+pathPartSep+"pxseed"+pathPartSep+"www"+pathPartSep+"noderun.js";
            std::cout<<"jsmain:"<<jsmain<<std::endl;
            const char *nodejs__main__argv[]={"node",jsmain.c_str(),"pxseedServer2023/entry",nullptr};
            nodejs__main(3,nodejs__main__argv);
            ret->resolve();
        })
        );
        #endif

        #ifndef __ANDROID__
        {
            char *exepathC=new char[1024];
            size_t exepathSize=1024;
            uv_exepath(exepathC,&exepathSize);
            string exepathCpp(exepathC);
            delete[] exepathC;
            if(exepathCpp.find('\\')!=std::string::npos){
                pathPartSep="\\";
            }
            auto dirPartEndAt=exepathCpp.find_last_of(pathPartSep[0]);
            if(dirPartEndAt==std::string::npos){
                pxseedLoaderDataDir="";
            }else{
                pxseedLoaderDataDir=exepathCpp.substr(0,dirPartEndAt)+pathPartSep+"data";
            }
            initPxseedEnviron();
        }
        #endif
        
        inited=1;
    }

}

extern "C"{
    //For dll user. NOTE:Will leak TJS Runtime, So only call once for one process. 
    extern void xplat_tjsloader_start_once(int waitExitRequested){
        pxprpc_PxseedLoader::init();
        pxprpc_PxseedLoader::tjsstart();
        if(waitExitRequested){
            pxprpc_PxseedLoader::waitForPxseedLoaderExit();
        }
    }

    //Override the data dir computed from the exe path. Must be called after the
    //runtime bridge is inited and before xplat_tjsloader_start_script_file.
    extern void xplat_tjsloader_set_data_dir(const char *dataDir){
        if(dataDir!=nullptr){
            pxprpc_PxseedLoader::pxseedLoaderDataDir=dataDir;
        }
    }

    //Same as xplat_tjsloader_start_once, but import the given JS file instead of
    //"boot0.js". Used by the test runner (launcher/tests/tjsrun.c).
    extern void xplat_tjsloader_start_script_file(const char *jsFilePath,int waitExitRequested){
        pxprpc_PxseedLoader::init();
        pxprpc_PxseedLoader::tjsstartWithScript(jsFilePath==nullptr?pxprpc_PxseedLoader::string():pxprpc_PxseedLoader::string(jsFilePath),true);
        if(waitExitRequested){
            pxprpc_PxseedLoader::waitForPxseedLoaderExit();
        }
    }

    //0 if the script was imported, 1 if the runtime or the script start failed.
    extern int xplat_tjsloader_get_last_start_result(){
        return pxprpc_PxseedLoader::lastStartFailed;
    }
    
}