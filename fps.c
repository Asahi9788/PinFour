#define wWinMainCRTStartup contextStart
#define _tls_index contextTls
#define _fltused checkFlt
#include "PinFour.c"
#include <stdio.h>
static void inject(GUID guid, DWORD pid, USHORT event, U64 start, int rate, int n, int is32, U64 swap, DWORD flags){
    BYTE record[64]={0};
    EVENT_RECORD e={0};
    e.UserData=record;e.UserDataLength=sizeof(record);
    e.EventHeader.ProviderId=guid;
    e.EventHeader.ProcessId=pid;
    e.EventHeader.EventDescriptor.Id=event;
    if(is32)e.EventHeader.Flags=EVENT_HEADER_FLAG_32_BIT_HEADER;
    if(event==184){*(DWORD*)(record+4)=(DWORD)swap;}
    else{*(U64*)record=swap;*(DWORD*)(record+(is32?4:8))=flags;}
    for(int i=0;i<n;i++){
        e.EventHeader.TimeStamp.QuadPart=start+i*freq.QuadPart/rate;
        present(&e);
    }
}
#define TEST(want) {int got=fromTrace(); printf("expected %d, got %d\n",want,got); if(got!=want)return 1;}
int main(){
    QueryPerformanceFrequency(&freq);
    setFocusSource(100,(HWND)321);
    U64 t=ticks()-freq.QuadPart;focusSince=t;
    inject(dxgi,200,42,t,130,130,0,430,0);TEST(-1);
    inject(dxgi,100,42,t,160,160,0,430,1);TEST(-1);
    inject(dxgi,100,42,t,60,60,0,1,0);TEST(60);
    inject(dxgi,100,42,t,24,24,0,2,0);TEST(60);
    inject(dxg,100,184,t,60,60,0,321,0);TEST(60);
    setFocusSource(202,(HWND)207);TEST(-1);focusSince=t;
    inject(d3d9,202,1,t,45,45,1,111,0);TEST(45);
    setFocusSource(333,(HWND)123);focusSince=t;
    inject(dxg,444,184,t,120,120,0,123,0);TEST(120);
    setFocusSource(55,(HWND)921);focusSince=t;
    inject(dxgi,55,42,t,144,144,1,1,0);TEST(144);
    return 0;
}


