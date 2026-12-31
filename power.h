// PinFour 1.3: power for Ryzen 5600X, GTX 1660, B550M and Antec AP500.
// Milliwatts internally. Tables are assumptions, not a calibration.
#define GPU_REFERENCE_MW 120000
#define BOARD_RAM_FANS_MW 22000
#define AP_RATED_MW 500000
typedef struct {int x,y;} Knot;
static int interp(const Knot *points,unsigned n,int x){
    if(x<=points[0].x)return points[0].y;
    for(unsigned i=1;i<n;i++)if(x<=points[i].x){
        int length=points[i].x-points[i-1].x;
        int delta=points[i].y-points[i-1].y;
        LONGLONG offset=(LONGLONG)(x-points[i-1].x)*delta;
        return points[i-1].y+(int)((offset+(delta<0?-length/2:length/2))/length);
    }
    return points[n-1].y;
}
static int supplyPpm(int dc){
    // Output load (ppm of the 500 W rating), efficiency (ppm).
    // The listed 85% is used as the assumed peak. Other points are
    // modelling assumptions. Interpolate without rounding to whole watts.
    static const Knot points[]={
        {50000,700000},{100000,770000},{200000,820000},{300000,840000},
        {500000,850000},{750000,840000},{1000000,820000}
    };
    int load=(int)(((U64)dc*1000000+AP_RATED_MW/2)/AP_RATED_MW);
    return interp(points,COUNT(points),load);
}
static int cpuLoss(int ppt){
    // Added VRM losses: fixed controller cost at low loads, increasing
    // conduction losses at higher current. PPT already includes SoC.
    static const Knot points[]={
        {0,0},{15000,1800},{30000,2500},{60000,3900},{90000,6000},
        {125000,9500},{180000,16000},{250000,27000}
    };
    return interp(points,COUNT(points),ppt);
}
static int correctedGpu(int raw,UINT coreMHz,UINT memoryMHz){
    if(raw<=0 || raw>180000)return -1;
    // An idle report near 1 W on this board is implausible. Only raise
    // the floor at elevated clocks. Never add to measured board power.
    static const Knot core[]={{300,0},{900,1200},{1530,2500}};
    static const Knot memory[]={{405,0},{1000,1400},{4001,5000}};
    int floor=8000+interp(core,COUNT(core),coreMHz)+interp(memory,COUNT(memory),memoryMHz);
    return raw>floor?raw:floor;
}
static int estimateAcMw(int ppt,int board,int disks){
    if(ppt<1000 || ppt>250000 || board<=0 || board>180000 || disks<0 || disks>15000)return -1;
    int dc=ppt+cpuLoss(ppt)+board+BOARD_RAM_FANS_MW+disks;
    int eff=supplyPpm(dc);
    return (int)(((U64)dc*1000000+eff/2)/eff);
}

// 1 Hz physical-disk statistics. Query-only handles, no sector reads,
// no disk writes or filenames. Each SSD contributes a single estimate.
#include <winioctl.h>
typedef struct {
    const char *model;
    int idle,read,write,missing;
    HANDLE h;
    DISK_PERFORMANCE prev;
    BOOL ready;
} Drive;
static Drive ssds[]={
    {"KIOXIA-EXCERIA SATA SSD",100,1600,1600,1300},
    {"KINGSTON SA400S37240G",195,642,1535,1300},
    {"SAMSUNG MZVLB256HAHQ",600,5900,5700,1400}
};
static int diskEstimate(const Drive *s,const DISK_PERFORMANCE *a,const DISK_PERFORMANCE *b){
    LONGLONG elapsed=b->QueryTime.QuadPart-a->QueryTime.QuadPart;
    LONGLONG idle=b->IdleTime.QuadPart-a->IdleTime.QuadPart;
    LONGLONG rd=b->BytesRead.QuadPart-a->BytesRead.QuadPart;
    LONGLONG wr=b->BytesWritten.QuadPart-a->BytesWritten.QuadPart;
    if(elapsed<1000000 || elapsed>30000000 || idle<0 || rd<0 || wr<0 ||
       rd>(1LL<<40) || wr>(1LL<<40))return s->missing;
    if(!rd && !wr)return s->idle;
    // IdleTime measures non-overlapped time. Use a 0..1000 busy ratio.
    LONGLONG busy=elapsed>idle?elapsed-idle:0;
    int active=(int)((rd*s->read+wr*s->write)/(rd+wr));
    return s->idle+(int)((busy*(active-s->idle)+elapsed/2)/elapsed);
}
static int disksMw(void){
    int total=0;
    for(unsigned i=0;i<COUNT(ssds);i++){
        Drive *s=&ssds[i];
        DISK_PERFORMANCE p={0};DWORD got=0;
        if(s->h && DeviceIoControl(s->h,IOCTL_DISK_PERFORMANCE,NULL,0,&p,sizeof(p),&got,NULL)
                && got>=sizeof(p)){
            total+=s->ready?diskEstimate(s,&s->prev,&p):s->missing;
            s->prev=p;s->ready=TRUE;
        }else{
            s->ready=FALSE;
            total+=s->missing;
        }
    }
    return total;
}
static void openDisks(void){
    for(int i=0;i<3;i++){
        WCHAR path[40];wsprintfW(path,L"\\\\.\\PhysicalDrive%d",i);
        HANDLE h=CreateFileW(path,0,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL);
        if(h==INVALID_HANDLE_VALUE)continue;
        STORAGE_PROPERTY_QUERY q={0};DWORD got=0;BYTE buf[1024]={0};
        if(DeviceIoControl(h,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),buf,sizeof(buf),&got,NULL)
            && got>=sizeof(STORAGE_DEVICE_DESCRIPTOR) && got<=sizeof(buf)){
            STORAGE_DEVICE_DESCRIPTOR *d=(void*)buf;
            if(!d->RemovableMedia && d->ProductIdOffset && d->ProductIdOffset<got){
                const char *model=(const char*)buf+d->ProductIdOffset;
                for(unsigned j=0;j<COUNT(ssds);j++){
                    Drive *s=&ssds[j];
                    unsigned len=(unsigned)lstrlenA(s->model),k=0;
                    if(s->h || len>got-d->ProductIdOffset)continue;
                    while(k<len && model[k]==s->model[k])k++;
                    if(k==len){s->h=h;h=NULL;break;}
                }
            }
        }
        if(h)CloseHandle(h);
    }
    disksMw();
}
static void closeDisks(void){
    for(unsigned i=0;i<COUNT(ssds);i++){
        if(ssds[i].h)CloseHandle(ssds[i].h);
        ssds[i].h=NULL;ssds[i].ready=FALSE;
    }
}

// x64 Windows D3DKMT_QUERYADAPTERINFO & D3DKMT_ADAPTER_PERFDATA.
typedef struct {UINT handle,type;void *data;UINT bytes;} KmtInfo;
typedef struct {
    UINT physical,pad;
    U64 memoryClock,maxMemoryClock,overclock,bandwidth,pcie;
    UINT rpm,permille,temp;
    BYTE powerState,reserved[3];
} KmtPower;
_Static_assert(sizeof(KmtPower)==64,"unexpected WDDM structure");
static LONG (WINAPI *readAdapter)(KmtInfo*);
static LONG (WINAPI *closeAdapter)(UINT*);
static UINT adapter;
static void dropPowerGpu(void){
    if(adapter){closeAdapter(&adapter);adapter=0;}
}
static int boardPower(UINT handle){
    KmtPower d={0};
    KmtInfo q={handle,62,&d,sizeof(d)};
    if(readAdapter(&q)<0 || !d.permille || d.permille>1500)return -1;
    int raw=(int)d.permille*(GPU_REFERENCE_MW/1000);
    if(raw>=15500)return raw;
    // KMTQAITYPE_NODEPERFDATA (61), 3D node 0 of this GTX 1660.
    U64 node[7]={0};
    KmtInfo clocks={handle,61,node,sizeof(node)};
    UINT core=readAdapter(&clocks)>=0?(UINT)(node[1]/1000000):0;
    return correctedGpu(raw,core,(UINT)(d.memoryClock/1000000));
}
static int gpuMw(void){
    if(adapter){
        int v=boardPower(adapter);
        if(v>0)return v;
        dropPowerGpu();
    }
    HMODULE gdi=GetModuleHandleW(L"gdi32.dll");
    LONG (WINAPI *list)(Adapters*)=(void*)GetProcAddress(gdi,"D3DKMTEnumAdapters");
    closeAdapter=(void*)GetProcAddress(gdi,"D3DKMTCloseAdapter");
    readAdapter=(void*)GetProcAddress(gdi,"D3DKMTQueryAdapterInfo");
    Adapters a={0};
    if(!list || !closeAdapter || !readAdapter || list(&a)<0)return -1;
    int v=-1;
    for(UINT j=0;j<a.count && j<COUNT(a.entries);j++){
        UINT id[7]={0},h=a.entries[j].handle;
        KmtInfo ids={h,31,id,sizeof(id)};
        // A virtual monitor can alias this same board. Count it only once.
        if(!adapter && readAdapter(&ids)>=0 && id[1]==0x10de && id[2]==0x2184){
            v=boardPower(h);
            if(v>0){adapter=h;continue;}
        }
        closeAdapter(&h);
    }
    return v;
}

// Minimal C bindings for AMD Ryzen Master SDK 2.14.2.3330, MSVC x64.
// Only the public CPU monitoring interface is used. Slots and data
// offsets checked against the installed IPlatform/IDeviceManager/ICPUEx
// headers. Reject different SDK versions before making virtual calls.
#define SDK_DIR L"C:\\Program Files\\AMD\\RyzenMasterSDK\\bin"
#define SDK_PLATFORM SDK_DIR L"\\Platform.dll"
#define SDK_DEVICE SDK_DIR L"\\Device.dll"
typedef struct AmdObject { void **vt; } AmdObject;
typedef AmdObject *(*GetPlatformFn)(void);
typedef unsigned char (*InitFn)(AmdObject*,const char*,unsigned char);
typedef unsigned char (*UnInitFn)(AmdObject*);
typedef AmdObject *(*ManagerFn)(AmdObject*);
typedef AmdObject *(*DeviceFn)(AmdObject*,int,unsigned long);
typedef int (*ReadPmFn)(AmdObject*,void*);
static HMODULE amdLib,deviceLib;
static AmdObject *platform,*device;
static BOOL matchesSdk(const WCHAR *path){
    DWORD n=GetFileVersionInfoSizeW(path,NULL);
    if(!n || n>65536)return FALSE;
    void *buf=HeapAlloc(GetProcessHeap(),0,n);
    if(!buf)return FALSE;
    VS_FIXEDFILEINFO *fi=NULL;UINT size=0;
    BOOL ok=GetFileVersionInfoW(path,0,n,buf) && VerQueryValueW(buf,L"\\",(void**)&fi,&size)
        && size>=sizeof(*fi) && fi->dwSignature==0xfeef04bd
        && fi->dwFileVersionMS==MAKELONG(14,2) && fi->dwFileVersionLS==MAKELONG(3330,2);
    HeapFree(GetProcessHeap(),0,buf);
    return ok;
}
static void openCpu(void){
    if(!matchesSdk(SDK_PLATFORM) || !matchesSdk(SDK_DEVICE))return;
    DWORD flags=LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32;
    deviceLib=LoadLibraryExW(SDK_DEVICE,NULL,flags);
    if(!deviceLib)return;
    amdLib=LoadLibraryExW(SDK_PLATFORM,NULL,flags);
    if(!amdLib)return;
    GetPlatformFn get=(GetPlatformFn)GetProcAddress(amdLib,"GetPlatform");
    if(!get)return;
    AmdObject *p=get();
    if(!p || !((InitFn)p->vt[0])(p,NULL,1))return;
    platform=p;
    AmdObject *m=((ManagerFn)p->vt[2])(p);
    if(m)device=((DeviceFn)m->vt[3])(m,0,0); // GetDevice(dtCPU,0)
}
static void closeCpu(void){
    device=NULL;
    if(platform){((UnInitFn)platform->vt[1])(platform);platform=NULL;}
    if(amdLib){FreeLibrary(amdLib);amdLib=NULL;}
    if(deviceLib){FreeLibrary(deviceLib);deviceLib=NULL;}
}
static int cpuMw(void){
    if(!device)return -1;
    // Reuse one zero-initialized PMTable (384 bytes in the retail SDK).
    // Its first member is the PowerMonitor union, current PPT is float #1.
    static union {U64 align[48];float data[96];} pm;
    pm.data[1]=-1;
    if(((ReadPmFn)device->vt[77])(device,&pm)!=0)return -1;
    float w=pm.data[1];
    return w>=1.f && w<=250.f?(int)(1000.f*w+.5f):-1;
}

// Keep driver initialization and reads off the overlay's message thread.
#define WM_POWER_SAMPLE (WM_APP+12)
static HANDLE sensorStop,sensorTick,sensorThread;
// The existing UI timer closes each one-second interval. The worker
// takes three interior readings plus a final reading on that signal.
// At most four CPU/GPU pairs and one disk delta are needed per interval.
typedef struct{int cpu,board;} Pair;
static int averageWatts(const Pair *p,unsigned n,int disks){
    if(n==0 || n>4)return -1;
    int sum=0;
    for(unsigned i=0;i<n;i++){
        int mw=estimateAcMw(p[i].cpu,p[i].board,disks);
        if(mw<0)return -1;
        sum+=mw;
    }
    return (sum+(int)n*500)/((int)n*1000);
}
static DWORD WINAPI pollPower(void *arg){
    HWND wnd=(HWND)arg;
    HANDLE events[]={sensorStop,sensorTick};
    openDisks();openCpu();
    Pair samples[4];
    unsigned n=0;
    U64 last=0;
    for(;;){
        DWORD timeout=INFINITE;
        if(last && n<3){
            U64 now=GetTickCount64(),due=last+250*(n+1);
            timeout=now<due?(DWORD)(due-now):0;
        }
        DWORD r=WaitForMultipleObjects(2,events,FALSE,timeout);
        if(r!=WAIT_OBJECT_0+1 && r!=WAIT_TIMEOUT)break;
        U64 at=GetTickCount64();
        // Discard unfinished history after suspend or a delayed desktop.
        if(last && at-last>1700){n=0;last=0;if(r==WAIT_TIMEOUT)continue;}
        samples[n].cpu=cpuMw();
        samples[n].board=gpuMw();
        n++;
        if(r==WAIT_TIMEOUT)continue;
        int watts=averageWatts(samples,n,disksMw());
        n=0;last=at;
        PostMessageW(wnd,WM_POWER_SAMPLE,(WPARAM)watts,0);
    }
    closeDisks();dropPowerGpu();closeCpu();return 0;
}
static void beginPower(HWND w){
    sensorStop=CreateEventW(NULL,TRUE,FALSE,NULL);
    sensorTick=CreateEventW(NULL,FALSE,FALSE,NULL);
    if(sensorStop && sensorTick)
        sensorThread=CreateThread(NULL,0,pollPower,w,0,NULL);
}
static void endPower(void){
    if(sensorThread){
        SetEvent(sensorStop);
        WaitForSingleObject(sensorThread,3000);
        CloseHandle(sensorThread);
    }
    if(sensorStop)CloseHandle(sensorStop);
    if(sensorTick)CloseHandle(sensorTick);
}

