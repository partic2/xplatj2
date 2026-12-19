/*
  tjsrun - run a JS file in the pxseedloader tjs runtime.

  It is the test counterpart of launcher.c: the same bootstrap (dlopen the
  pxprpc runtime bridge, ensure it is inited), but instead of "data/boot0.js"
  it imports the JS file given on the command line.

  Usage: tjsrun [--data <data-dir>] [-n|--no-wait] <js-file>

    --data <dir>   Use <dir> as the pxseedloader data dir (the dir holding
                   "tjs-initialize/", "pxseed/" and "boot0.js") instead of
                   "<exe-dir>/data". When this option is used the "./res" to
                   "./data" copy is skipped.
    -n, --no-wait  Return immediately after the script is started. By default
                   tjsrun waits until the script requests the exit (the test
                   harness calls tjs.exit(...)).

  Exit code: 0 on success, 1 when the environment or the script failed to start.

  Examples:
    tjsrun js/run-all.js
    tjsrun --data D:/tmp/MINGW-x86_64_release/data js/run-all.js
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef __WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "../fs_copy.c"


static char *current_dir;
static char *flagfilepath="./data/pxseedloader-flags.txt";

#ifdef __WIN32
static const char pathSep='\\';
#else
static const char pathSep='/';
#endif

#ifdef __WIN32
static void *dlopen(const char *name,int flag){
  return LoadLibrary(name);
}
static void *dlsym(void *dll,const char *name){
  return (void *)(GetProcAddress((HMODULE)dll, name));
}
static int dlclose(void *dll){
  return FreeLibrary((HMODULE)dll);
}
static char *dlerror(){
  return (char *)"dlerror is not supported on windows";
}
#endif

static int isPathAbsolute(const char *path){
  if(path==NULL||path[0]==0)return 0;
  if(path[0]=='/'||path[0]=='\\')return 1;
  if(((path[0]>='a'&&path[0]<='z')||(path[0]>='A'&&path[0]<='Z'))&&path[1]==':'&&(path[2]=='/'||path[2]=='\\')){
    return 1;
  }
  return 0;
}

/* free by caller. Returns NULL when the current dir can not be read. */
static char *absolutePathOf(const char *path){
  if(path==NULL)return NULL;
  if(isPathAbsolute(path)){
    char *r=(char *)malloc(strlen(path)+1);
    strcpy(r,path);
    return r;
  }
  char cwd[4096];
  if(getcwd(cwd,sizeof(cwd))==NULL)return NULL;
  size_t cwdLen=strlen(cwd);
  size_t pathLen=strlen(path);
  char *r=(char *)malloc(cwdLen+1+pathLen+1);
  memcpy(r,cwd,cwdLen);
  r[cwdLen]=pathSep;
  memcpy(r+cwdLen+1,path,pathLen);
  r[cwdLen+1+pathLen]=0;
  return r;
}

/* free by caller. Returns the dir part of an absolute path, or "" without separator. */
static char *dirNameOf(const char *path){
  const char *p=strrchr(path,'/');
  const char *p2=strrchr(path,'\\');
  if(p2>p)p=p2;
  if(p==NULL){
    char *r=(char *)malloc(1);
    r[0]=0;
    return r;
  }
  size_t len=p-path;
  char *r=(char *)malloc(len+1);
  memcpy(r,path,len);
  r[len]=0;
  return r;
}

/* free by caller */
static char *joinPath(const char *dir,const char *name){
  size_t dirLen=strlen(dir);
  size_t nameLen=strlen(name);
  int needSep=dirLen>0&&dir[dirLen-1]!='/'&&dir[dirLen-1]!='\\';
  char *r=(char *)malloc(dirLen+needSep+nameLen+1);
  memcpy(r,dir,dirLen);
  if(needSep)r[dirLen]=pathSep;
  memcpy(r+dirLen+needSep,name,nameLen);
  r[dirLen+needSep+nameLen]=0;
  return r;
}

static int fileExists(const char *path){
  FILE *f=fopen(path,"rb");
  if(f==NULL)return 0;
  fclose(f);
  return 1;
}

static void printUsage(const char *exename){
  printf("tjsrun - run a JS file in the pxseedloader tjs runtime.\n");
  printf("Usage: %s [--data <data-dir>] [-n|--no-wait] <js-file>\n",exename);
  printf("  --data <dir>   use <dir> as the pxseedloader data dir (default: <exe-dir>/data).\n");
  printf("  -n, --no-wait  do not wait for the exit request of the script.\n");
  printf("Example: %s js/run-all.js\n",exename);
}

static void loadMainDll(const char *scriptPath,const char *dataDir,int waitExitRequested){
   void *rtbridgeDll=dlopen("libpxprpc_rtbridge",1);
    if(rtbridgeDll==NULL){
        printf("pxprpc runtime bridge first try failed. %s\n",dlerror());
        rtbridgeDll=dlopen("libpxprpc_rtbridge.so",1);
    }
    if(rtbridgeDll==NULL){
        printf("pxprpc runtime bridge second try failed.%s\n",dlerror());
        rtbridgeDll=dlopen("libpxprpc_rtbridge.dll",1);
    }
    if(rtbridgeDll==NULL){
        printf("pxprpc runtime bridge load failed.%s may be dependencies(libc++) is missing Or missing \".\" in LD_LIBRARY_PATH environment on Linux\n",dlerror());
        return;
    }
    const char *(*pxprpc_rtbridge_host_ensureInited)();
    pxprpc_rtbridge_host_ensureInited=(const char *(*)())(dlsym(rtbridgeDll,"pxprpc_rtbridge_host_ensureInited"));
    if(pxprpc_rtbridge_host_ensureInited==NULL){
        printf("pxprpc runtime bridge load failed. No entry found.\n");
        dlclose(rtbridgeDll);
        return;
    }
    const char *err=pxprpc_rtbridge_host_ensureInited();
    if(err!=NULL && strcmp(err,"inited")!=0){
        printf("pxprpc runtime bridge init failed. %s",err);
        return;
    }
    printf("pxprpc runtime bridge loaded.\n");
    if(dataDir!=NULL){
        /* --data given: the data dir is provided by the caller. */
        void (*xplat_tjsloader_set_data_dir)(const char *);
        xplat_tjsloader_set_data_dir=(void (*)(const char *))(dlsym(rtbridgeDll,"xplat_tjsloader_set_data_dir"));
        if(xplat_tjsloader_set_data_dir==NULL){
            printf("xplat_tjsloader_set_data_dir not found in pxprpc runtime bridge.\n");
            return;
        }
        xplat_tjsloader_set_data_dir(dataDir);
    }
    void (*xplat_tjsloader_start_script_file)(const char *,int);
    xplat_tjsloader_start_script_file=(void (*)(const char *,int))(dlsym(rtbridgeDll,"xplat_tjsloader_start_script_file"));
    if(xplat_tjsloader_start_script_file==NULL){
        printf("xplat_tjsloader_start_script_file not found in pxprpc runtime bridge.\n");
        return;
    }
    xplat_tjsloader_start_script_file(scriptPath,waitExitRequested);
    int (*xplat_tjsloader_get_last_start_result)();
    xplat_tjsloader_get_last_start_result=(int (*)())(dlsym(rtbridgeDll,"xplat_tjsloader_get_last_start_result"));
    if(xplat_tjsloader_get_last_start_result!=NULL&&xplat_tjsloader_get_last_start_result()!=0){
        exit(1);
    }
}

int main(int argc, char *argv[]) {
    const char *scriptArg=NULL;
    const char *dataArg=NULL;
    int waitExitRequested=1;
    int i1;
    for(i1=1;i1<argc;i1++){
      if(strcmp(argv[i1],"-n")==0||strcmp(argv[i1],"--no-wait")==0){
        waitExitRequested=0;
      }else if(strcmp(argv[i1],"-h")==0||strcmp(argv[i1],"--help")==0){
        printUsage(argv[0]);
        return 0;
      }else if(strcmp(argv[i1],"--data")==0){
        if(i1+1>=argc){
          printf("--data requires a directory argument.\n");
          printUsage(argv[0]);
          return 1;
        }
        i1++;
        dataArg=argv[i1];
      }else if(scriptArg==NULL){
        scriptArg=argv[i1];
      }else{
        printf("Unexpected argument: %s\n",argv[i1]);
        printUsage(argv[0]);
        return 1;
      }
    }
    if(scriptArg==NULL){
      printUsage(argv[0]);
      return 1;
    }
    /* Resolve before chdir, so the paths are relative to the caller's cwd. */
    char *scriptPath=absolutePathOf(scriptArg);
    if(scriptPath==NULL){
      printf("Cannot resolve the path of the script file.\n");
      return 1;
    }
    char *dataDir=NULL;
    if(dataArg!=NULL){
      dataDir=absolutePathOf(dataArg);
      if(dataDir==NULL){
        printf("Cannot resolve the path of the data dir.\n");
        return 1;
      }
    }

    char *thisPath = argv[0];
    char *pch;
    FILE *flagfile;
    for (pch = thisPath + strlen(thisPath); pch >= thisPath; pch--) {
      if (*pch == '/' || *pch == '\\') {
        break;
      }
    }
    if(pch>=thisPath){
      current_dir = (char *)malloc(pch - thisPath + 2);
      memcpy(current_dir, thisPath, pch - thisPath + 1);
      current_dir[pch - thisPath + 1] = 0;
      chdir(current_dir);
    }

    if(dataDir==NULL){
      /* Same flow as launcher.c: the first run copies ./res into ./data. */
      #if defined __linux__
        mkdir("./data",0777);
      #endif

      #if defined _WIN32
        mkdir("./data");
      #endif

      flagfile = fopen(flagfilepath, "r");
      if(flagfile==NULL){
        if(fs_copy_tree("./res","./data")!=0){
          printf("failed to copy ./res to ./data.\n");
          return 1;
        }
        flagfile = fopen(flagfilepath, "r");
      }
      if (flagfile == NULL) {
        printf("flag file %s not found.\n",flagfilepath);
        printf("Run tjsrun from the launcher release dir, or pass --data <dir>.\n");
        return 1;
      }
      fclose(flagfile);
    }else{
      char *check=joinPath(dataDir,"tjs-initialize/all.js");
      if(!fileExists(check)){
        printf("warning: %s is not found, the tjs runtime will not be initialized.\n",check);
      }
      free(check);
      #ifdef __WIN32
      {
        /* The data dir belongs to a release dir which also holds the dlls. */
        char *dllDir=dirNameOf(dataDir);
        SetDllDirectoryA(dllDir);
        free(dllDir);
      }
      #endif
    }

    loadMainDll(scriptPath,dataDir,waitExitRequested);

    free(scriptPath);
    if(dataDir!=NULL)free(dataDir);
    return 0;
}
