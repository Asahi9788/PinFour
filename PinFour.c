// PinFour - Windows x64 - v1.3, non-activating, double-click to exit
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <winver.h>

#define COUNT(a) (sizeof(a)/sizeof(*a))
typedef unsigned long long U64;
static int metrics[5]={-1,-1,-1,-1,-1};
static DWORD activePid;
static HWND target;
static LARGE_INTEGER freq;
static U64 ticks(void){ LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static U64 ft(FILETIME t){return ((U64)t.dwHighDateTime<<32)|t.dwLowDateTime;}
static int cpu(void){
    static U64 lastIdle,lastTotal;
    FILETIME i,k,u;
    if(!GetSystemTimes(&i,&k,&u)) return -1;
    U64 total=ft(k)+ft(u),busyDelta=total-lastTotal, idle=ft(i)-lastIdle;
    int value=lastTotal && busyDelta && idle<=busyDelta ?
      (int)(((busyDelta-idle)*100+busyDelta/2)/busyDelta) : -1;
    lastTotal=total; lastIdle=ft(i);
    return value;
}

// PerfLib v2: request just GPU Engine, counter 1, all process instances.
// Read raw 100 ns running times and aggregate deltas per physical engine.
__declspec(dllimport) ULONG WINAPI PerfOpenQueryHandle(LPCWSTR,HANDLE*);
__declspec(dllimport) ULONG WINAPI PerfAddCounters(HANDLE,void*,DWORD);
__declspec(dllimport) ULONG WINAPI PerfQueryCounterData(HANDLE,void*,DWORD,DWORD*);
__declspec(dllimport) ULONG WINAPI PerfCloseQueryHandle(HANDLE);
static HANDLE query;
static BYTE *items;
static DWORD capacity;
static void gpuBegin(void){
    struct { GUID set; DWORD status,size,counter,instance,index,reserved; WCHAR name[4]; } spec={
        {0x978c167d,0x4764,0x4d9c,{0x98,0x24,0x14,0x74,0x73,0x51,0xdc,0x81}},
        0,sizeof(spec),1,0xffffffff,0,0,L"*"
    };
    if(!PerfOpenQueryHandle(NULL,&query)){
        if(PerfAddCounters(query,&spec,sizeof(spec)) || spec.status){
            PerfCloseQueryHandle(query);query=NULL;
        }
    }
}
static int gpu(void){
    if(!query)return -1;
    DWORD bytes=0;
    DWORD r=PerfQueryCounterData(query,items,capacity,&bytes);
    if(r==ERROR_NOT_ENOUGH_MEMORY || r==ERROR_MORE_DATA || r==ERROR_INSUFFICIENT_BUFFER){
        if(bytes>4194304)return -1;
        if(items)HeapFree(GetProcessHeap(),0,items);
        capacity=bytes+16384;
        items=HeapAlloc(GetProcessHeap(),0,capacity);
        if(!items){capacity=0;return -1;}
        r=PerfQueryCounterData(query,items,capacity,&bytes);
    }
    if(r || bytes<72 || bytes>capacity)return -1;
    struct Block {
        DWORD size,count; U64 time,ns100,frequency; SYSTEMTIME st;
        DWORD status,type,length,reserved,instancesSize,n;
    } *hdr=(void*)items;
    if(!hdr->count || hdr->status || hdr->type!=4)return -1;
    static U64 last;
    U64 interval=hdr->ns100-last;last=hdr->ns100;
    static struct Counter{U64 key,t;} rows[2][4096];
    static struct {U64 key,delta;} engines[256];
    static int side;
    struct Counter *old=rows[side]; side^=1; struct Counter *cur=rows[side];
    for(UINT i=0;i<4096;i++)cur[i].key=0;
    unsigned used=0; U64 peak=0; BOOL valid=FALSE;
    BYTE *p=items+sizeof(*hdr),*end=items+bytes;
    for(DWORD k=0;k<hdr->n && end-p>=24;k++){
        DWORD len=*(DWORD*)p;
        if(len<10 || len>end-p-16)return -1;
        WCHAR *name=(void*)(p+8),*limit=(void*)(p+len);
        p+=len;
        DWORD payload=*(DWORD*)p,step=*(DWORD*)(p+4);
        if(step<8 || step>end-p)return -1;
        p+=step;
        if(payload!=8 || step<16)continue;
        U64 value=*(U64*)(p-step+8);
        // Hash complete instance and suffix without the PID.
        U64 key=5381,engine=5381; unsigned separators=0;
        for(;name<limit && *name;name++){
            if(*name=='_')separators++;
            key=(key*33)^*name;
            if(separators>=2)engine=(engine*33)^*name;
        }
        if(separators<3 || !key || k>=4000)continue;
        unsigned a=(key^(key>>32))&4095,b=a;
        while(cur[a].key)a=(a+1)&4095;
        cur[a].key=key;cur[a].t=value;
        while(old[b].key && old[b].key!=key)b=(b+1)&4095;
        if(!old[b].key || old[b].t>value)continue;
        unsigned j=0;while(j<used && engines[j].key!=engine)j++;
        if(j==used){
            if(used==COUNT(engines))continue;
            engines[j].key=engine;engines[j].delta=0;used++;
        }
        engines[j].delta+=value-old[b].t;
        if(peak<engines[j].delta)peak=engines[j].delta;
        valid=TRUE;
    }
    if(!valid || !interval || interval>50000000)return -1;
    return peak>=interval?100:(int)((100*peak+interval/2)/interval);
}

// x64 layout of the WDDM statistics query. Only read the leading output
// fields (adapter: segment/node/source counts, process source: Frame).
typedef struct {UINT type; LUID luid; HANDLE process; UINT out[194]; U64 index;} Stats;
_Static_assert(sizeof(Stats)==0x328, "requires x64");
typedef struct {UINT handle; LUID id; UINT sources; BOOL visible;} Adapter;
typedef struct {UINT count; Adapter entries[16];} Adapters;
static LONG (WINAPI *readStats)(Stats*);
static struct {LUID id; UINT source,prev; BOOL valid;} sources[64];
static unsigned sourceCount;
static void scan(void){
    HMODULE gdi=GetModuleHandleW(L"gdi32.dll");
    LONG (WINAPI *list)(Adapters*)=(void*)GetProcAddress(gdi,"D3DKMTEnumAdapters");
    LONG (WINAPI *release)(UINT*)=(void*)GetProcAddress(gdi,"D3DKMTCloseAdapter");
    readStats=(void*)GetProcAddress(gdi,"D3DKMTQueryStatistics");
    Adapters a={0}; sourceCount=0;
    if(!list || !release || !readStats || list(&a)<0)return;
    for(UINT j=0;j<a.count && j<COUNT(a.entries);j++){
        Stats q={0}; q.luid=a.entries[j].id;
        if(readStats(&q)>=0){
            for(UINT k=0;k<q.out[2] && sourceCount<COUNT(sources);k++){
                sources[sourceCount].id=q.luid;
                sources[sourceCount].source=k;
                sources[sourceCount++].valid=FALSE;
            }
        }
        release(&a.entries[j].handle);
    }
}
static int frameRate(BOOL changed){
    static U64 previous;
    static BOOL seen;
    U64 now=ticks(), elapsed=now-previous;
    previous=now;
    if(changed)seen=FALSE;
    HANDLE h=activePid? OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,activePid):NULL;
    UINT peak=0; BOOL sampled=FALSE;
    Stats q={0}; q.type=8; q.process=h;
    for(unsigned j=0;j<sourceCount;j++){
        q.luid=sources[j].id; q.index=sources[j].source;
        if(!h || readStats(&q)<0){sources[j].valid=FALSE; continue;}
        if(!changed && sources[j].valid && q.out[0]>=sources[j].prev){
            UINT delta=q.out[0]-sources[j].prev;
            if(delta>peak)peak=delta;
            sampled=TRUE;
        }
        sources[j].valid=TRUE; sources[j].prev=q.out[0];
    }
    if(h) CloseHandle(h);
    if(!sampled || !elapsed || elapsed>3*freq.QuadPart) return -1;
    if(peak)seen=TRUE;
    U64 rate=(peak*(U64)freq.QuadPart+elapsed/2)/elapsed;
    return seen && rate<=9999 ? (int)rate : -1;
}

#include "present.h"
#include "power.h"
static U64 lastPower;
static HFONT labelFont,valueFont;
static int dpi,width,height;
static int px(int n){return MulDiv(n,dpi,96);}
static HFONT font(int size,int weight,const WCHAR *family){
    return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
           OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,family);
}
static void place(HWND w){
    HMONITOR screen=MonitorFromWindow(target,MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi={sizeof(mi)};
    if(!GetMonitorInfoW(screen,&mi))return;
    int d=GetDpiForWindow(w);
    if(!d)d=96;
    BOOL resize=d!=dpi;
    if(resize){
        dpi=d; width=px(463); height=px(30);
        if(labelFont)DeleteObject(labelFont);
        if(valueFont)DeleteObject(valueFont);
        labelFont=font(13,FW_SEMIBOLD,L"Segoe UI");
        valueFont=font(17,FW_BOLD,L"Consolas");
    }
    int x=mi.rcMonitor.left,y=mi.rcMonitor.top;
    RECT r; GetWindowRect(w,&r);
    if(resize || r.left!=x || r.top!=y || !IsWindowVisible(w) || GetWindow(w,GW_HWNDPREV))
        SetWindowPos(w,HWND_TOPMOST,x,y,width,height,SWP_NOACTIVATE|SWP_NOOWNERZORDER|SWP_SHOWWINDOW);

}
static void format(WCHAR *out,int i){
    if(metrics[i]<0)lstrcpyW(out,L"--");
    else if(i==4)wsprintfW(out,L"\x2248%dW",metrics[i]);
    else wsprintfW(out,i?L"%d%%":L"%d",metrics[i]);
}
static void updateCaption(HWND w){
    WCHAR s[5][16],caption[112];
    for(int i=0;i<5;i++)format(s[i],i);
    wsprintfW(caption,L"FPS %s   RAM %s   CPU %s   GPU %s   PWR %s",s[0],s[1],s[2],s[3],s[4]);
    SetWindowTextW(w,caption);
    InvalidateRect(w,NULL,FALSE);
}
static void sample(HWND w){
    HWND fg=GetForegroundWindow();
    DWORD pid=0;
    if(fg)GetWindowThreadProcessId(fg,&pid);
    BOOL changed=activePid!=pid || target!=fg;
    target=fg; activePid=pid;
    if(changed && worker)setFocusSource(pid,fg);
    static BOOL skipped;
    int live=worker?fromTrace():-1;
    metrics[0]=live>=0?live:frameRate(changed || skipped);
    skipped=live>=0;
    MEMORYSTATUSEX mem={sizeof(mem)};
    metrics[1]=GlobalMemoryStatusEx(&mem)?(int)mem.dwMemoryLoad:-1;
    metrics[2]=cpu();
    metrics[3]=gpu();
    place(w);
    if(!lastPower || ticks()-lastPower>freq.QuadPart*3)metrics[4]=-1;
    if(sensorThread)SetEvent(sensorTick);
    updateCaption(w);
}
static void paint(HWND w){
    static const WCHAR *labels[]={L"FPS",L"RAM",L"CPU",L"GPU",L"PWR"};
    static const COLORREF colors[]={RGB(90,240,190),RGB(144,201,255),
                                   RGB(255,200,119),RGB(203,174,255),RGB(255,154,156)};
    PAINTSTRUCT ps; HDC dst=BeginPaint(w,&ps);
    HDC dc=CreateCompatibleDC(dst);
    HBITMAP bmp=CreateCompatibleBitmap(dst,width,height);
    HGDIOBJ oldBmp=SelectObject(dc,bmp);
    RECT bg={0,0,width,height};
    HBRUSH brush=GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc,RGB(15,20,28));
    FillRect(dc,&bg,brush);
    SetBkMode(dc,TRANSPARENT);
    HGDIOBJ oldFont=SelectObject(dc,labelFont);
    for(int i=0;i<5;i++){
        int x=i*89;
        if(i){
            RECT line={px(x),px(8),px(x)+1,px(22)};
            SetDCBrushColor(dc,RGB(65,72,84)); FillRect(dc,&line,brush);
        }
        RECT k={px(x+10),0,px(x+45),height};
        SelectObject(dc,labelFont); SetTextColor(dc,colors[i]);
        DrawTextW(dc,labels[i],-1,&k,DT_SINGLELINE|DT_VCENTER|DT_LEFT);
        WCHAR value[16]; format(value,i);
        RECT v={px(x+(i==4?43:38)),px(1),px(x+(i==4?98:80)),height};
        SelectObject(dc,valueFont); SetTextColor(dc,RGB(255,255,255));
        DrawTextW(dc,value,-1,&v,DT_SINGLELINE|DT_VCENTER|DT_RIGHT);
    }
    BitBlt(dst,0,0,width,height,dc,0,0,SRCCOPY);
    SelectObject(dc,oldFont); SelectObject(dc,oldBmp);
    DeleteObject(bmp); DeleteDC(dc); EndPaint(w,&ps);
}
static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
        case WM_NCHITTEST:return HTCLIENT;
        case WM_LBUTTONDBLCLK:PostMessageW(w,WM_CLOSE,0,0);return 0;
        case WM_ENDSESSION:if(wp)stopTrace();return 0;
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint(w);return 0;
        case WM_DISPLAYCHANGE:scan();return 0;
        case WM_POWER_SAMPLE:
            lastPower=ticks();
            if(metrics[4]!=(int)wp){metrics[4]=(int)wp;updateCaption(w);}
            return 0;
        case WM_TIMER:
            sample(w);return 0;
        case WM_HOTKEY:case WM_CLOSE:DestroyWindow(w); return 0;
        case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
static const WCHAR app[]=L"PinFour.Overlay.13.5E3C7D19";
static int run(HINSTANCE inst){
    HANDLE quit=CreateEventW(NULL,TRUE,FALSE,L"Local\\PinFour.Exit.13.5E3C7D19");
    if(!quit || GetLastError()==ERROR_ALREADY_EXISTS){
        if(quit){SetEvent(quit);CloseHandle(quit);}
        else {HWND other=FindWindowW(app,NULL); if(other)PostMessageW(other,WM_CLOSE,0,0);}
        return 0;
    }
    // Give the prior release time to stop its ETW session and release its hotkey.
    for(int ver=12;ver>=11;--ver){
        WCHAR ev[64],cls[64];
        wsprintfW(ev,L"Local\\PinFour.Exit.%d.5E3C7D19",ver);
        HANDLE previous=OpenEventW(EVENT_MODIFY_STATE,FALSE,ev);
        if(!previous)continue;
        wsprintfW(cls,L"PinFour.Overlay.%d.5E3C7D19",ver);
        HWND prior=FindWindowW(cls,NULL);
        DWORD pid=0;
        if(prior)GetWindowThreadProcessId(prior,&pid);
        HANDLE wait=pid?OpenProcess(SYNCHRONIZE,FALSE,pid):NULL;
        SetEvent(previous);CloseHandle(previous);
        if(wait){WaitForSingleObject(wait,3000);CloseHandle(wait);}
    }
    HANDLE old=OpenEventW(EVENT_MODIFY_STATE,FALSE,L"Local\\PinFour.Exit.5E3C7D19");
    if(old){SetEvent(old);CloseHandle(old);}
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW c={0}; c.hInstance=inst;c.lpfnWndProc=proc;c.lpszClassName=app;
    c.style=CS_DBLCLKS;c.hCursor=LoadCursorW(NULL,IDC_ARROW);
    if(!RegisterClassW(&c))return 1;
    DWORD ext=WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST;
    HWND w=CreateWindowExW(ext,app,L"",WS_POPUP,0,0,1,1,NULL,NULL,inst,NULL);
    if(!w)return 2;
    SetLayeredWindowAttributes(w,0,225,LWA_ALPHA);
    QueryPerformanceFrequency(&freq);
    scan();gpuBegin();
    startTrace();
    beginPower(w);
    sample(w);
    RegisterHotKey(w,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F10);
    SetTimer(w,1,1000,NULL);
    MSG msg;
    while(MsgWaitForMultipleObjects(1,&quit,FALSE,INFINITE,QS_ALLINPUT)==WAIT_OBJECT_0+1){
        while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)){
            if(msg.message==WM_QUIT)goto done;
            DispatchMessageW(&msg);
        }
    }
done:
    if(IsWindow(w))DestroyWindow(w);
    stopTrace();
    endPower();
    if(query)PerfCloseQueryHandle(query);
    if(items)HeapFree(GetProcessHeap(),0,items);
    if(labelFont)DeleteObject(labelFont);
    if(valueFont)DeleteObject(valueFont);
    CloseHandle(quit);
    return 0;
}

DWORD _tls_index;
int _fltused;
void wWinMainCRTStartup(void){ExitProcess(run(GetModuleHandleW(NULL)));}

