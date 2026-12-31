// Windows ETW consumer. Only graphics Present events, no files or game hooks.
#include <evntrace.h>
#include <evntcons.h>
static const GUID dxgi={0xca11c036,0x0102,0x4a2d,{0xa6,0xad,0xf0,0x3c,0xfe,0xd5,0xd3,0xc9}};
static const GUID d3d9={0x783aca0a,0x790e,0x4d7f,{0x84,0x51,0xaa,0x85,0x05,0x11,0xc6,0xb9}};
static const GUID dxg={0x802ec45a,0x1e99,0x4b83,{0x99,0x20,0x87,0xc9,0x82,0x77,0xba,0x9d}};
static TRACEHANDLE session,consumer;
static HANDLE worker;
static WCHAR logger[80];
static struct TraceProps {EVENT_TRACE_PROPERTIES p; WCHAR space[256];} props;
static SRWLOCK lock=SRWLOCK_INIT;
static DWORD focusPid, focusHwnd;
static U64 focusSince;
#define NSAMPLES 2048
typedef struct {
    U64 swap,last;
    DWORD source,pid,head,count;
    DWORD times[NSAMPLES];
} Stream;
static Stream streams[12];
static void setFocusSource(DWORD pid,HWND w){
    AcquireSRWLockExclusive(&lock);
    focusSince=ticks();focusPid=pid;focusHwnd=(DWORD)(ULONG_PTR)w;
    for(unsigned i=0;i<COUNT(streams);i++)streams[i].source=0;
    ReleaseSRWLockExclusive(&lock);
}
// Individual swap chains and providers are never added together.
static void pushFrame(DWORD source,DWORD pid,U64 swap,U64 time){
    Stream *s=streams;
    for(unsigned i=0;i<COUNT(streams);i++){
        Stream *x=streams+i;
        if(x->source==source && x->pid==pid && x->swap==swap){s=x;break;}
        if(!x->source || (s->source && x->last<s->last))s=x;
    }
    if(s->source!=source || s->pid!=pid || s->swap!=swap){
        s->head=s->count=0;s->source=source;s->pid=pid;s->swap=swap;s->last=0;
    }
    if(time<=s->last)return;
    if(time-s->last>(U64)freq.QuadPart)s->count=0;
    s->last=time;
    DWORD stamp=(DWORD)time;
    while(s->count && stamp-s->times[(s->head-s->count)&(NSAMPLES-1)]>(DWORD)freq.QuadPart)s->count--;
    s->times[s->head]=stamp;
    s->head=(s->head+1)&(NSAMPLES-1);
    if(s->count<NSAMPLES)s->count++;
}
static void WINAPI present(PEVENT_RECORD e){
    EVENT_HEADER *h=&e->EventHeader;
    DWORD tag=h->ProviderId.Data1,id=h->EventDescriptor.Id,pid=h->ProcessId;
    U64 time=h->TimeStamp.QuadPart,swap=0;
    unsigned size=(h->Flags&EVENT_HEADER_FLAG_32_BIT_HEADER)?4:8;
    const BYTE *p=e->UserData;
    DWORD source=0,hwnd=0;
    if(!pid || !p)return;
    if((tag==dxgi.Data1 && (id==42 || id==55)) || (tag==d3d9.Data1 && id==1)){
        if(e->UserDataLength<size+4)return;
        if(tag==dxgi.Data1 && (p[size]&1))return; // DXGI_PRESENT_TEST
        swap=size==4?*(const DWORD*)p:*(const U64*)p;
        source=tag==dxgi.Data1?1:2;
    }else if(tag==dxg.Data1 && id==184){
        if(e->UserDataLength<20+size)return;
        // hContext, hWindow, VidPnSourceId, FlipInterval, Flags, ReturnStatus
        if((LONG)*(const DWORD*)(p+16+size)<0)return;
        hwnd=*(const DWORD*)(p+4);
        swap=hwnd?hwnd:*(const DWORD*)p;
        source=3;
    }else return;
    AcquireSRWLockExclusive(&lock);
    if(focusPid && time>=focusSince && (pid==focusPid || (hwnd && hwnd==focusHwnd))){
        pushFrame(source,pid,swap,time);
    }
    ReleaseSRWLockExclusive(&lock);
}
static int fromTrace(void){
    int fps=-1; unsigned best=0;
    AcquireSRWLockShared(&lock);
    U64 now=ticks();
    for(unsigned i=0;i<COUNT(streams);i++){
        Stream *s=streams+i;
        if(!s->source || s->count<2 || now<s->last || now-s->last>freq.QuadPart*3/2)continue;
        DWORD span=(DWORD)s->last-s->times[(s->head-s->count)&(NSAMPLES-1)];
        if(!span || span<freq.QuadPart/10)continue;
        U64 value=((U64)(s->count-1)*freq.QuadPart+span/2)/span;
        if(!value || value>9999)continue;
        // Prefer the primary user-mode swap chain; kernel is a fallback for
        // other runtimes and rendering processes presenting to this HWND.
        unsigned score=(s->source<3?10000:0)+s->count;
        if(score>best){best=score;fps=(int)value;}
    }
    ReleaseSRWLockShared(&lock);
    return fps;
}
static DWORD WINAPI pump(void *unused){
    (void)unused;return ProcessTrace(&consumer,1,NULL,NULL);
}
static ULONG enable(const GUID *guid,U64 keyword,USHORT first,USHORT second){
    struct { BYTE include,reserved; USHORT n,ids[2]; } ids={1,0,second?2:1,{first,second}};
    EVENT_FILTER_DESCRIPTOR d={(U64)&ids,4+2*ids.n,0x80000200}; // EVENT_FILTER_TYPE_EVENT_ID
    ENABLE_TRACE_PARAMETERS par={0};par.Version=2;par.EnableFilterDesc=&d;par.FilterDescCount=1;
    return EnableTraceEx2(session,guid,EVENT_CONTROL_CODE_ENABLE_PROVIDER,5,keyword,0,1000,&par);
}
static void stopTrace(void){
    if(session){
        ControlTraceW(session,NULL,&props.p,EVENT_TRACE_CONTROL_STOP);
        session=0;
    }
    if(consumer && consumer!=(TRACEHANDLE)-1)CloseTrace(consumer);
    if(worker){ WaitForSingleObject(worker,2000);CloseHandle(worker);worker=NULL; }
    consumer=0;
}
static void setupProps(void){
    EVENT_TRACE_PROPERTIES *p=&props.p;
    ZeroMemory(&props,sizeof(props));
    p->Wnode.BufferSize=sizeof(props);
    p->Wnode.Flags=WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext=1; // QPC clock
    p->LoggerNameOffset=sizeof(*p);
    p->BufferSize=8;p->MinimumBuffers=3;p->MaximumBuffers=16;p->FlushTimer=1;
    p->LogFileMode=EVENT_TRACE_REAL_TIME_MODE|EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
}
static ULONG startTrace(void){
    DWORD sid=0;ProcessIdToSessionId(GetCurrentProcessId(),&sid);
    wsprintfW(logger,L"PinFour.Present.5E3C7D19.%lu",sid);
    setupProps();
    ULONG rc=StartTraceW(&session,logger,&props.p);
    if(rc==ERROR_ALREADY_EXISTS){
        // One instance per interactive session. Recover our own orphaned trace.
        if(!ControlTraceW(0,logger,&props.p,EVENT_TRACE_CONTROL_STOP)){
            setupProps();rc=StartTraceW(&session,logger,&props.p);
        }
    }
    if(rc){session=0;return rc;}
    EVENT_TRACE_LOGFILEW log={0};
    log.LoggerName=logger;log.EventRecordCallback=present;
    log.ProcessTraceMode=PROCESS_TRACE_MODE_REAL_TIME|PROCESS_TRACE_MODE_EVENT_RECORD|PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    consumer=OpenTraceW(&log);
    if(consumer==(TRACEHANDLE)-1){rc=GetLastError();stopTrace();return rc;}
    ULONG a=enable(&dxgi,2,42,55),b=enable(&d3d9,2,1,0),c=enable(&dxg,1,184,0);
    if(a && b && c){stopTrace();return a;}
    worker=CreateThread(NULL,0,pump,NULL,0,NULL);
    if(!worker){rc=GetLastError();stopTrace();return rc;}
    return 0;
}

