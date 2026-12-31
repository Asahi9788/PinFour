#define wWinMainCRTStartup vStart
#define _tls_index vTls
#define _fltused vFlt
#include "PinFour.c"
#include <stdio.h>
#define CHECK(e) do{if(!(e)){printf("FAIL %s at %d\n",#e,__LINE__);return 1;}}while(0)
int main(){
    CHECK(matchesSdk(SDK_PLATFORM) && matchesSdk(SDK_DEVICE));
    CHECK(supplyPpm(50000)==770000 && supplyPpm(100000)==820000 && supplyPpm(250000)==850000);
    CHECK(cpuLoss(30000)==2500 && cpuLoss(60000)==3900 && cpuLoss(125000)==9500);
    CHECK(correctedGpu(960,300,405)==8000 && correctedGpu(960,1530,4001)==15500);
    CHECK(correctedGpu(14200,300,405)==14200 && correctedGpu(67000,1935,4001)==67000);
    CHECK(correctedGpu(0,300,405)==-1 && correctedGpu(-1,0,0)==-1);
    int prev=0;
    for(int i=1000;i<=250000;i+=10){
        int w=estimateAcMw(i,8000,895);
        CHECK(w>0 && w<500000);
        if(prev)CHECK(w-prev<30 && w>prev);
        prev=w;
    }
    Pair frame[4]={{30000,8000},{45000,28000},{63000,65000},{71000,120000}};
    int sum=0;
    for(int i=0;i<4;i++){
        int mw=estimateAcMw(frame[i].cpu,frame[i].board,895);
        printf("ppt=%d board=%d ac=%d mW\n",frame[i].cpu,frame[i].board,mw);
        sum+=mw;
    }
    CHECK(averageWatts(frame,4,895)==(sum+2000)/4000);
    CHECK(averageWatts(frame,0,895)==-1);
    frame[2].cpu=-1;CHECK(averageWatts(frame,4,895)==-1);
    frame[2].cpu=50000;frame[1].board=-1;CHECK(averageWatts(frame,4,895)==-1);
    DISK_PERFORMANCE a={0},b={0};
    b.QueryTime.QuadPart=10000000;
    for(int i=0;i<3;i++){
       Drive *s=&ssds[i];b.BytesRead.QuadPart=b.BytesWritten.QuadPart=0;
       CHECK(diskEstimate(s,&a,&b)==s->idle);
       b.BytesRead.QuadPart=100000;CHECK(diskEstimate(s,&a,&b)==s->read);
       b.BytesWritten.QuadPart=100000;b.BytesRead.QuadPart=0;CHECK(diskEstimate(s,&a,&b)==s->write);
       b.IdleTime.QuadPart=5000000;CHECK(diskEstimate(s,&a,&b)==(s->idle+s->write+1)/2);
       b.IdleTime.QuadPart=0;CHECK(diskEstimate(s,&b,&a)==s->missing);
    }
    printf("fallback disk power %d\n",disksMw()); CHECK(disksMw()==4000);
    openDisks();
    for(int i=0;i<3;i++){printf("SSD %d ready %d\n",i,ssds[i].ready);CHECK(ssds[i].ready);}
    for(int k=0;k<3;k++){
       Sleep(1000);int d=disksMw(),g=gpuMw();
       printf("disk sum=%dmW, GPU=%dmW\n",d,g);
       CHECK(d>=895 && d<=9035 && g>=8000);
    }
    closeDisks();dropPowerGpu();
    puts("PASS");
    return 0;
}
