#define UNICODE 1
#define _UNICODE 1
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>
#include <stdint.h>
#include <stdlib.h>
#include <process.h>
#define UPDATE (WM_APP+10)
#define FINISHED (WM_APP+11)
#define CAP 2048
static HWND window,edit[4],bar,status,run,readback,folder,licenses,lang;
static HFONT regular,title,bold;
static WCHAR temp[CAP],paths[4][CAP],logpath[CAP];
static int running,scale=96;
static int px(int n){return MulDiv(n,scale,96);}
static HFONT font(int size,int weight){return CreateFontW(-px(size),0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");}
static HWND control(LPCWSTR cl,LPCWSTR label,DWORD style,int x,int y,int w,int h,int id,HFONT f){
 HWND c=CreateWindowExW(!wcscmp(cl,L"EDIT")?WS_EX_CLIENTEDGE:0,cl,label,WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(w),px(h),window,(HMENU)(INT_PTR)id,GetModuleHandleW(NULL),NULL);
 SendMessageW(c,WM_SETFONT,(WPARAM)f,TRUE);return c;
}
static void dialog(int index,int dir){
 WCHAR selection[CAP]={0};
 if(dir){
  BROWSEINFOW bi={0};bi.hwndOwner=window;bi.lpszTitle=index==1?L"Select the folder containing revisions, or an existing content\\server folder":L"Select an output folder on your PC";
  bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE pid=SHBrowseForFolderW(&bi);if(!pid)return;
  BOOL ok=SHGetPathFromIDListW(pid,selection);CoTaskMemFree(pid);if(!ok)return;
 }else{
  OPENFILENAMEW of={0};of.lStructSize=sizeof(of);of.hwndOwner=window;of.lpstrFile=selection;of.nMaxFile=CAP;
  of.lpstrFilter=index==0?L"Global 3.7.1 (*.apk)\0*.apk\0\0":index==1?L"Android assets (*.7z, *.zip)\0*.7z;*.zip\0\0":L"Master data (*.bin.e)\0*.bin.e\0\0";
  of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;if(!GetOpenFileNameW(&of))return;
 }
 SetWindowTextW(edit[index],selection);
}
static void cleanup(const WCHAR *root){
 WCHAR path[CAP],spec[CAP];WIN32_FIND_DATAW f;
 swprintf(spec,CAP,L"%ls\\*",root);HANDLE h=FindFirstFileW(spec,&f);
 if(h!=INVALID_HANDLE_VALUE){
  do{
   if(!wcscmp(f.cFileName,L".")||!wcscmp(f.cFileName,L".."))continue;
   if(swprintf(path,CAP,L"%ls\\%ls",root,f.cFileName)<0)continue;
   if(f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY){
    if(f.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)RemoveDirectoryW(path);else cleanup(path);
   }else DeleteFileW(path);
  }while(FindNextFileW(h,&f));FindClose(h);
 }
 RemoveDirectoryW(root);
}
static int unpack(void){
 WCHAR app[CAP],base[CAP],path[CAP],guid[64];GUID g;
 if(temp[0])return 1;
 DWORD size=GetTempPathW(CAP,base);
 if(!size||size>CAP-420||FAILED(CoCreateGuid(&g))||!StringFromGUID2(&g,guid,64))return 0;
 swprintf(path,CAP,L"%lsReinNX-%ls",base,guid);
 if(!CreateDirectoryW(path,NULL))return 0;
 wcscpy(temp,path);
 DWORD k=GetModuleFileNameW(NULL,app,CAP);if(!k||k>=CAP)goto bad;
 FILE* src=_wfopen(app,L"rb");if(!src)goto bad;
 unsigned char tail[16];uint64_t start;
 if(_fseeki64(src,-16,SEEK_END)||fread(tail,1,16,src)!=16||memcmp(tail,"RNXPKG01",8))goto broken;
 memcpy(&start,tail+8,8);if(_fseeki64(src,start,SEEK_SET))goto broken;
 for(;;){
  uint32_t len,n;char rel[300];WCHAR name[300];
  if(fread(&len,4,1,src)!=1)goto broken;
  if(!len)break;
  if(len>=300||fread(&n,4,1,src)!=1||n>64000000||fread(rel,1,len,src)!=len)goto broken;
  rel[len]=0;
  if(strstr(rel,"..")||strchr(rel,':')||strchr(rel,'\\')||rel[0]=='/'||!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,rel,-1,name,300))goto broken;
  if(swprintf(path,CAP,L"%ls\\%ls",temp,name)<0)goto broken;
  for(WCHAR* p=path+wcslen(temp)+1;*p;p++)if(*p=='/'){*p=0;CreateDirectoryW(path,NULL);*p='\\';}
  FILE* out=_wfopen(path,L"wb");if(!out)goto broken;
  while(n){unsigned char buf[32768];size_t want=n<sizeof(buf)?n:sizeof(buf);
   if(fread(buf,1,want,src)!=want||fwrite(buf,1,want,out)!=want){fclose(out);goto broken;}n-=(uint32_t)want;
  }
  if(fclose(out))goto broken;
 }
 fclose(src);return 1;
broken:fclose(src);
bad:cleanup(temp);temp[0]=0;return 0;
}
static void notify(int n,const WCHAR *s){SendMessageW(window,UPDATE,(WPARAM)(INT_PTR)n,(LPARAM)s);}
static unsigned __stdcall worker(void* unused){
 HANDLE rd=NULL,wr=NULL;DWORD code=1;FILE *log=NULL;
 SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
 WCHAR cmd[CAP+180],exe[CAP+24];
 if(!unpack()){notify(-1,L"Cannot unpack Setup. Check the EXE and available space in TEMP.");goto done;}
 if(!CreatePipe(&rd,&wr,&sa,0)||!SetHandleInformation(rd,HANDLE_FLAG_INHERIT,0)){notify(-1,L"Could not open the worker output pipe.");goto done;}
 STARTUPINFOW si={0};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;si.hStdOutput=si.hStdError=wr;
 si.hStdInput=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,NULL);
 PROCESS_INFORMATION pi={0};
 swprintf(exe,CAP+24,L"%ls\\python.exe",temp);
 swprintf(cmd,CAP+180,L"\"%ls\" -I -B -X utf8 setup\\worker.py",exe);
 BOOL created=CreateProcessW(exe,cmd,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,temp,&si,&pi);
 CloseHandle(si.hStdInput);CloseHandle(wr);wr=NULL;
 if(!created){notify(-1,L"Cannot start the embedded worker.");goto done;}
 log=_wfopen(logpath,L"wb");
 char input[4096],line[8192];size_t pos=0;DWORD got;
 while(ReadFile(rd,input,sizeof(input),&got,NULL)&&got){
  if(log){fwrite(input,1,got,log);fflush(log);}
  for(DWORD j=0;j<got;j++){
   if(input[j]=='\n'){
    line[pos]=0;pos=0;
    if(line[0]=='@'){
     char* end;int n=(int)strtol(line+1,&end,10);WCHAR text[8192];
     if(*end==' '&&MultiByteToWideChar(CP_UTF8,0,end+1,-1,text,8192))notify(n,text);
    }
   }else if(input[j]!='\r'&&pos<sizeof(line)-1)line[pos++]=input[j];
  }
 }
 WaitForSingleObject(pi.hProcess,INFINITE);GetExitCodeProcess(pi.hProcess,&code);CloseHandle(pi.hProcess);CloseHandle(pi.hThread);
done:if(log)fclose(log);if(wr)CloseHandle(wr);if(rd)CloseHandle(rd);PostMessageW(window,FINISHED,code,0);return 0;
}
static void start(LPCWSTR action){
 LPCWSTR keys[]={L"RNX_APK",L"RNX_DUMP",L"RNX_MASTER",L"RNX_OUT"};
 for(int i=0;i<4;i++){GetWindowTextW(edit[i],paths[i],CAP);SetEnvironmentVariableW(keys[i],paths[i]);}
 if((!*action && !paths[0][0])||!paths[3][0]){MessageBoxW(window,L"Select the APK and an output folder.",L"ReinNX",MB_OK);return;}
 WCHAR code[40];GetWindowTextW(lang,code,40);
 SetEnvironmentVariableW(L"RNX_ACTION",action);
 SetEnvironmentVariableW(L"RNX_LANG",code);
 SetEnvironmentVariableW(L"RNX_READBACK",SendMessageW(readback,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0");
 running=1;
 for(int i=1;i<=24;i++)if(GetDlgItem(window,i))EnableWindow(GetDlgItem(window,i),FALSE);
 SetWindowTextW(status,L"Preparing components…");SendMessageW(bar,PBM_SETPOS,0,0);
 uintptr_t t=_beginthreadex(NULL,0,worker,NULL,0,NULL);
 if(t)CloseHandle((HANDLE)t);else {SetWindowTextW(status,L"Could not start the Setup thread.");PostMessageW(window,FINISHED,1,0);}
}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM wp,LPARAM lp){
 switch(m){
 case WM_COMMAND:{
  if(running)return 0;int id=LOWORD(wp);
  if(id>=1&&id<=4)dialog(id-1,id==4);
  if(id==5)dialog(1,1);
  if(id==6)start(L"");
  if(id==20)start(L"export");
  if(id==21)start(L"build");
  if(id==22)start(L"fonts");
  if(id==23)start(L"restore");
  if(id==24){
   WCHAR file[CAP]={0};OPENFILENAMEW of={0};
   of.lStructSize=sizeof(of);of.hwndOwner=h;of.lpstrFile=file;of.nMaxFile=CAP;
   of.lpstrFilter=L"Bunker language pack (*.json)\0*.json\0\0";
   of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
   if(GetOpenFileNameW(&of)){SetEnvironmentVariableW(L"RNX_PACK",file);start(L"import");}
  }
  if(id==7){WCHAR path[CAP];GetWindowTextW(edit[3],path,CAP);ShellExecuteW(h,L"open",L"explorer.exe",path,NULL,SW_NORMAL);}
  if(id==8&&unpack()){WCHAR path[CAP+32];swprintf(path,CAP+32,L"%ls\\notices.txt",temp);ShellExecuteW(h,L"open",L"notepad.exe",path,NULL,SW_NORMAL);}
  if(id==9)ShellExecuteW(h,L"open",L"notepad.exe",logpath,NULL,SW_NORMAL);
  return 0;}
 case UPDATE:
  if((INT_PTR)wp>=0)SendMessageW(bar,PBM_SETPOS,wp,0);
  SetWindowTextW(status,(WCHAR*)lp);return 0;
 case FINISHED:{
  running=0;for(int i=1;i<=24;i++)if(GetDlgItem(h,i))EnableWindow(GetDlgItem(h,i),TRUE);
  if(wp==11){
   WCHAR message[1500];GetWindowTextW(status,message,1500);MessageBoxW(h,message,L"ReinNX languages",MB_OK);
  }else if(wp==10){
   SetWindowTextW(status,L"Profile ready. Only player.seed in ReinUpdate needs to be copied.");
   MessageBoxW(h,L"Merge the rein-nx folder from ReinUpdate into the root of your microSD. Keep your existing game files and saves. Update the NRO separately. For offline play, rename any existing /rein-nx/bunker-host.txt to bunker-host.off.",L"Done",MB_OK);
  }else if(!wp){
   SetWindowTextW(status,paths[1][0]?L"Files ready. Copy rein-nx to the microSD root. For offline play, disable bunker-host.txt.":L"APK prepared for testing only. Add Android assets and master data for offline play.");
   MessageBoxW(h,paths[1][0]?
       L"Copy rein-nx to the root of your microSD. Keep existing saves.\n\nPlace rein-nx.nro in /switch/rein-nx/. For offline play, rename any existing /rein-nx/bunker-host.txt to bunker-host.off.":
       L"Unity test only. For gameplay, select Android assets and master data and prepare the files again. Do not copy this test over an existing installation.",
       paths[1][0]?L"Files ready":L"APK only",MB_OK);
  }else{
   WCHAR err[1500];GetWindowTextW(status,err,1500);MessageBoxW(h,err,L"Setup failed. See the log for details.",MB_ICONWARNING);
  }return 0;}
 case WM_CLOSE:if(running){MessageBoxW(h,L"Wait for Setup to finish before closing this window.",L"ReinNX",MB_OK);return 0;}DestroyWindow(h);return 0;
 case WM_DESTROY:PostQuitMessage(0);return 0;
 }
 return DefWindowProcW(h,m,wp,lp);
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE prev,PWSTR cmd,int show){
 SetProcessDPIAware();CoInitialize(NULL);
 INITCOMMONCONTROLSEX init={sizeof(init),ICC_PROGRESS_CLASS|ICC_STANDARD_CLASSES};InitCommonControlsEx(&init);
 HDC dc=GetDC(NULL);scale=GetDeviceCaps(dc,LOGPIXELSY);ReleaseDC(NULL,dc);
 if(px(646)>GetSystemMetrics(SM_CYSCREEN))scale=96;
 regular=font(15,400);title=font(25,650);bold=font(15,600);
 WNDCLASSW cls={0};cls.hInstance=inst;cls.lpfnWndProc=proc;cls.hCursor=LoadCursorW(NULL,IDC_ARROW);cls.lpszClassName=L"ReinNXSetup";cls.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);
 RegisterClassW(&cls);
 DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;RECT rc={0,0,px(704),px(606)};AdjustWindowRect(&rc,style,FALSE);
 window=CreateWindowW(cls.lpszClassName,L"ReinNX Setup   ·   0.6.0",style,CW_USEDEFAULT,CW_USEDEFAULT,rc.right-rc.left,rc.bottom-rc.top,NULL,NULL,inst,NULL);
 if(!window)return 1;
 control(L"STATIC",L"Prepare your microSD",0,22,14,500,35,0,title);
 control(L"STATIC",L"Global 3.7.1 (ARM64)   ·   Download the NRO separately.",0,23,54,670,24,0,regular);
 LPCWSTR labels[]={L"Original APK",L"Android assets",L"Master data",L"Output folder"};
 for(int i=0;i<4;i++){
  int y=90+44*i;
  control(L"STATIC",labels[i],0,23,y+5,156,22,0,bold);
  edit[i]=control(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,181,y, i==1?312:405,29,11+i,regular);
  SendMessageW(edit[i],EM_SETLIMITTEXT,CAP-1,0);
  control(L"BUTTON",i==1?L"Archive…":L"Browse…",WS_TABSTOP,i==1?501:594,y-1,87,31,i+1,regular);
 }
 control(L"BUTTON",L"Folder…",WS_TABSTOP,594,133,87,31,5,regular);
 WCHAR home[CAP];if(SUCCEEDED(SHGetFolderPathW(NULL,CSIDL_PERSONAL,NULL,0,home))){wcscat(home,L"\\ReinSD");SetWindowTextW(edit[3],home);}
 GetTempPathW(CAP-50,logpath);wcscat(logpath,L"ReinNX-Setup.log");
 readback=control(L"BUTTON",L"Read back all data files after writing (slower)",WS_TABSTOP|BS_AUTOCHECKBOX,23,264,640,26,15,regular);
 control(L"STATIC",L"Select a 7z or ZIP archive, or a folder containing revisions. Leave Master data blank if the archive includes 20240404193219.bin.e.",0,23,296,655,44,0,regular);
 control(L"STATIC",L"Translation tools   /   Select the prepared PC folder above as Output folder.",0,23,344,665,23,0,bold);
 control(L"STATIC",L"Code",0,23,381,42,24,0,regular);
 lang=control(L"EDIT",L"ru",WS_TABSTOP|ES_AUTOHSCROLL,68,375,70,30,19,regular);
 SendMessageW(lang,EM_SETLIMITTEXT,30,0);
 control(L"BUTTON",L"Export text",WS_TABSTOP,148,374,119,32,20,regular);
 control(L"BUTTON",L"Build update",WS_TABSTOP,274,374,129,32,21,bold);
 control(L"BUTTON",L"Build fonts",WS_TABSTOP,410,374,113,32,22,regular);
 control(L"BUTTON",L"Restore English",WS_TABSTOP,530,374,151,32,23,regular);
 control(L"STATIC",L"Edit Translations/<code>/target or import a Bunker v1 JSON pack.",0,23,415,509,24,0,regular);
 control(L"BUTTON",L"Import pack...",WS_TABSTOP,530,410,151,29,24,regular);
 bar=control(PROGRESS_CLASSW,L"",PBS_SMOOTH,23,445,658,16,0,regular);SendMessageW(bar,PBM_SETRANGE32,0,100);
 status=control(L"STATIC",L"Your files stay on this PC. Setup downloads missing tools on first use.",SS_NOPREFIX,23,471,657,47,0,regular);
 control(L"BUTTON",L"Licenses",WS_TABSTOP,22,526,100,36,8,regular);
 control(L"BUTTON",L"View log",WS_TABSTOP,128,526,85,36,9,regular);
 folder=control(L"BUTTON",L"Open folder",WS_TABSTOP,220,526,153,36,7,regular);
 run=control(L"BUTTON",L"Prepare files",WS_TABSTOP|BS_DEFPUSHBUTTON,444,524,237,40,6,bold);
 control(L"STATIC",L"ReinNX  ·  Android Horizon NX — Aaronateataco  ·  Bunker — veritr1x",0,23,576,660,22,0,regular);
 ShowWindow(window,show);UpdateWindow(window);MSG msg;
 while(GetMessageW(&msg,NULL,0,0)>0)if(!IsDialogMessageW(window,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
 if(temp[0])cleanup(temp);CoUninitialize();return 0;
}
