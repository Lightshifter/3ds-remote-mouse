#include <assert.h>
#include "source/main.c"

typedef struct {int type;uint8_t data[512];size_t len;} Event;
static Event events[256];
static int eventCount;
static void emit(int type,const void *payload,size_t len){
 assert(eventCount<256);
 events[eventCount].type=type;
 events[eventCount].len=len;
 memcpy(events[eventCount].data,payload,len);
 eventCount++;
}
static Input in;
static int step(uint32_t held,int x,int y,int ms){
 nowMs+=(uint64_t)ms;in.held=held;in.tx=x;in.ty=y;
 return processInput(&in,1.0f/60.0f);
}
static int count(int type){
 int n=0;for(int i=0;i<eventCount;i++)if(events[i].type==type)n++;return n;
}
static int16_t val(int i,int off){
 return (int16_t)(events[i].data[off]|(events[i].data[off+1]<<8));
}
static void save(Canvas *c,const char *name){
 char path[128];snprintf(path,sizeof path,"build/%s.ppm",name);
 FILE *f=fopen(path,"wb");assert(f);
 fprintf(f,"P6\n%d 240\n255\n",c->w);
 for(int y=0;y<240;y++)for(int x=0;x<c->w;x++){
   Color p=c->px[y*400+x];
   fputc((p>>16)&255,f);fputc((p>>8)&255,f);fputc(p&255,f);
 }
 fclose(f);
}
int main(void){
 nowMs=1000;
 step(B_TOUCH,100,100,16);step(0,0,0,100);
 assert(count(P_CLICK)==1&&events[0].data[0]==0);
 eventCount=0;
 step(B_TOUCH,100,100,16);step(0,0,0,180);
 assert(count(P_CLICK)==0);
 step(B_TOUCH,100,100,16);step(B_TOUCH,106,100,16);step(0,0,0,16);
 assert(count(P_CLICK)==0&&count(P_MOVE)==1);
 assert(val(0,0)==9);

 eventCount=0;
 step(B_L,0,0,16);assert(buttons==1);
 step(B_L|B_A,0,0,16);assert(buttons==1);
 step(B_A,0,0,16);assert(buttons==1);
 step(0,0,0,16);assert(buttons==0);
 step(B_R,0,0,16);assert(buttons==2);
 step(B_B,0,0,16);assert(buttons==2);
 step(B_UP|B_Y,0,0,16);assert(keys==17);
 step(0,0,0,16);

 eventCount=0;
 step(B_TOUCH,barX(0)+10,220,16);assert(buttons==1);
 step(B_TOUCH,100,100,16);assert(buttons==1&&count(P_MOVE)==0);
 step(0,0,0,16);assert(buttons==0);

 eventCount=0;
 step(B_ZL,0,0,16);assert(count(P_MOVE)==1&&val(0,4)>0);
 step(B_ZR,0,0,16);assert(val(1,4)<0);
 step(0,0,0,16);
 eventCount=0;
 in.cy=120;step(0,0,0,16);
 assert(count(P_MOVE)==1&&val(0,2)<0&&val(0,4)==0);
 step(B_SELECT,0,0,16);step(0,0,0,16);
 assert(circleScroll);
 eventCount=0;step(0,0,0,16);
 assert(count(P_MOVE)==1&&val(0,4)>0);
 in.cy=0;circleScroll=false;
 in.sy=-120;eventCount=0;step(0,0,0,16);
 assert(count(P_MOVE)==1&&val(0,4)<0);in.sy=0;

 assert(step(B_X,0,0,16)==ACT_KB);step(0,0,0,16);
 step(B_TOUCH,barX(2)+5,220,16);
 assert(step(0,0,0,16)==ACT_KB);
 step(B_TOUCH,barX(4)+5,220,16);
 assert(step(0,0,0,16)==ACT_IP);
 step(B_TOUCH,barX(3)+5,220,16);step(0,0,0,16);
 assert(sensitivity==2);sensitivity=1;
 eventCount=0;
 step(B_TOUCH,150,8,16);step(0,0,0,16);
 assert(count(P_CLICK)==1&&events[0].data[0]==2);

 connection=CONNECTED;
 strcpy(pcName,"MY-PC");strcpy(pcIp,"192.168.1.25");
 packetCount=1284;lastPacketMs=nowMs;notice[0]=0;
 step(B_TOUCH,190,125,16);step(B_TOUCH,205,132,100);
 render();save(&top,"connected-top");save(&bottom,"connected-bottom");
 step(0,0,0,16);

 connection=DISCONNECTED;notice[0]=0;lastInputMs=0;
 for(int i=0;i<4;i++)ripples[i].active=false;
 render();save(&top,"searching-top");save(&bottom,"searching-bottom");
 assert(step(B_START|B_SELECT,0,0,16)==ACT_EXIT);
 puts("Input and preview checks passed.");
 return 0;
}
