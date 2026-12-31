#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <math.h>
#include "fonts.h"

typedef uint32_t Color;
#define BG       0x0B111A
#define PANEL    0x122238
#define PANEL2   0x192D45
#define BORDER   0x263D55
#define WHITE    0xF4F8FC
#define MUTED    0xA9BED0
#define DIM      0x7890A6
#define TEAL     0x38DDC0
#define EMERALD  0x22D985
#define GOLD     0xFFC653
#define CORAL    0xFF716F
#define BLUE     0x72B7FF
#include "protocol.h"
#include "official_protocol.h"

typedef struct { int w; Color px[400*240]; } Canvas;
static Canvas top = { .w=400 }, bottom = { .w=320 };

static int clampi(int v,int a,int b){return v<a?a:(v>b?b:v);}
static float clampf(float v,float a,float b){return v<a?a:(v>b?b:v);}
static Color mix(Color a,Color b,int alpha){
    if(alpha<=0)return a;
    if(alpha>=255)return b;
    int r=(((a>>16)&255)*(255-alpha)+((b>>16)&255)*alpha+127)/255;
    int g=(((a>>8)&255)*(255-alpha)+((b>>8)&255)*alpha+127)/255;
    int bl=((a&255)*(255-alpha)+(b&255)*alpha+127)/255;
    return (Color)((r<<16)|(g<<8)|bl);
}
static void blend(Canvas *c,int x,int y,Color col,int a){
    if(x<0||y<0||x>=c->w||y>=240)return;
    Color *p=&c->px[y*400+x];
    *p=mix(*p,col,a);
}
static void rect(Canvas *c,int x,int y,int w,int h,Color col){
    int x0=clampi(x,0,c->w),x1=clampi(x+w,0,c->w);
    int y0=clampi(y,0,240),y1=clampi(y+h,0,240);
    for(int j=y0;j<y1;j++)for(int i=x0;i<x1;i++)c->px[j*400+i]=col;
}
static void roundrect(Canvas *c,int x,int y,int w,int h,int r,Color col){
    if(w<=0||h<=0)return;
    if(r*2>w)r=w/2;
    if(r*2>h)r=h/2;
    for(int j=0;j<h;j++)for(int i=0;i<w;i++){
        float dx=0,dy=0;
        if(i<r)dx=r-(i+.5f);else if(i>=w-r)dx=i+.5f-(w-r);
        if(j<r)dy=r-(j+.5f);else if(j>=h-r)dy=j+.5f-(h-r);
        if(dx==0&&dy==0)blend(c,x+i,y+j,col,255);
        else {
            float dist=sqrtf(dx*dx+dy*dy);
            float cov=clampf(r-dist+.5f,0,1);
            if(cov>0)blend(c,x+i,y+j,col,(int)(cov*255));
        }
    }
}
static void card(Canvas *c,int x,int y,int w,int h){
    roundrect(c,x,y,w,h,7,BORDER);
    roundrect(c,x+1,y+1,w-2,h-2,6,PANEL);
}
static const Glyph *glyph(int f,unsigned char ch){
    if(ch<32||ch>126)ch='?';
    return &fonts[f].glyphs[ch-32];
}
static int textw(int f,const char *s){
    int w=0;for(;*s;s++)w+=glyph(f,(unsigned char)*s)->advance;return w;
}
/* y is the top of capital letters, giving consistent visual alignment. */
static void text(Canvas *c,int f,int x,int y,Color col,const char *s){
    int baseline=y-glyph(f,'H')->y;
    for(;*s;s++){
        const Glyph *g=glyph(f,(unsigned char)*s);
        for(int j=0;j<g->h;j++)for(int i=0;i<g->w;i++){
            int a=font_pixels[g->offset+j*g->w+i];
            if(a)blend(c,x+g->x+i,baseline+g->y+j,col,a);
        }
        x+=g->advance;
    }
}
static void right(Canvas *c,int f,int x,int y,Color col,const char *s){text(c,f,x-textw(f,s),y,col,s);}
static void center(Canvas *c,int f,int x,int y,Color col,const char *s){text(c,f,x-textw(f,s)/2,y,col,s);}
static void fmt(char *out,size_t n,const char *f,...){
 va_list ap;va_start(ap,f);vsnprintf(out,n,f,ap);va_end(ap);
}
#define FMT(buf,...) fmt(buf,sizeof(buf),__VA_ARGS__)

#define PAD_X 8
#define PAD_Y 17
#define PAD_W 304
#define PAD_H 188
#define BAR_Y 209
#define BAR_H 28

enum {
 B_A=1u<<0,B_B=1u<<1,B_SELECT=1u<<2,B_START=1u<<3,
 B_RIGHT=1u<<4,B_LEFT=1u<<5,B_UP=1u<<6,B_DOWN=1u<<7,
 B_R=1u<<8,B_L=1u<<9,B_X=1u<<10,B_Y=1u<<11,
 B_ZL=1u<<14,B_ZR=1u<<15,B_TOUCH=1u<<20
};
enum { T_NONE,T_PAD,T_LEFT,T_RIGHT,T_KB,T_SENS,T_IP,T_MIDDLE,T_MODE,T_PASS };
enum { ACT_NONE,ACT_KB,ACT_IP,ACT_PASS,ACT_EXIT };
enum { DISCONNECTED,HANDSHAKE,CONNECTED };

typedef struct {uint32_t held;int tx,ty,cx,cy,sx,sy;} Input;

static uint64_t nowMs;
static int connection=DISCONNECTED;
static char pcName[128]="",pcIp[16]="",manualIp[16]="",notice[128]="";
static uint64_t noticeUntil;
static int sensitivity=1;
static bool circleScroll=false,configDirty=false;
static char passwordHash[33] __attribute__((unused))="";
static bool passwordPrompt __attribute__((unused))=false,authBlocked=false;
static const char *sensNames[]={"LOW","MED","HIGH"};
static const float sensValues[]={0.85f,1.55f,2.65f};
static uint32_t packetCount,previousKeys;
static uint64_t lastInputMs,lastPacketMs;
static int lastDx,lastDy,lastWheel;
static uint8_t buttons,keys;
static float moveX,moveY,wheelAcc;
static bool bottomDirty=true,topDirty=true,suppressInput=false;
static int touchTarget=T_NONE;
static int startX,startY,prevX,prevY,curX,curY,maxTouchDist;
static uint64_t touchStart;
static bool touchMoved;
typedef struct {int x,y;uint64_t start;bool active;} Ripple;
static Ripple ripples[4];
static int nextRipple;

static void emit(int type,const void *payload,size_t len);

static void notify(const char *s){
 snprintf(notice,sizeof notice,"%s",s);noticeUntil=nowMs+2500;topDirty=true;
}
static bool inside(int x,int y,int a,int b,int w,int h){
 return x>=a&&y>=b&&x<a+w&&y<b+h;
}
static int barX(int i){return 9+i*61;}
static int hit(int x,int y){
 if(inside(x,y,PAD_X,PAD_Y,PAD_W,PAD_H))return T_PAD;
 for(int i=0;i<5;i++)if(inside(x,y,barX(i),BAR_Y,58,BAR_H))return T_LEFT+i;
 if(y>=0&&y<PAD_Y){
   if(x>=8&&x<100)return T_PASS;
   if(x>=105&&x<202)return T_MIDDLE;
   if(x>=207&&x<312)return T_MODE;
 }
 return T_NONE;
}
static void addRipple(int x,int y){
 ripples[nextRipple]=(Ripple){x,y,nowMs,true};
 nextRipple=(nextRipple+1)%4;bottomDirty=true;
}
static void click(int b){uint8_t v=(uint8_t)b;emit(P_CLICK,&v,1);}
static void setState(uint8_t b,uint8_t k){
 if(b!=buttons||k!=keys){
   buttons=b;keys=k;
   uint8_t p[2]={b,k};emit(P_STATE,p,2);
   bottomDirty=topDirty=true;
 }
}
static void clearInput(void){
 setState(0,0);touchTarget=T_NONE;
 moveX=moveY=wheelAcc=0;
 previousKeys=0;suppressInput=true;
 bottomDirty=topDirty=true;
}
static float axisCurve(float v,float dead,float max){
 float a=fabsf(v);
 if(a<=dead)return 0;
 float n=clampf((a-dead)/(max-dead),0,1);
 return (v<0?-1:1)*(0.25f*n+0.75f*n*n);
}
static int takeInt(float *v){
 int n=clampi((int)*v,-32767,32767);
 *v-=n;return n;
}
static void toggleCircle(void){
 circleScroll=!circleScroll;configDirty=true;
 notify(circleScroll?"Circle Pad now scrolls":"Circle Pad now moves the cursor");
 bottomDirty=topDirty=true;
}

static int processInput(const Input *in,float dt){
 uint32_t h=in->held,down=h&~previousKeys,up=previousKeys&~h;
 previousKeys=h;
 if((h&(B_START|B_SELECT))==(B_START|B_SELECT)){
   clearInput();return ACT_EXIT;
 }
 if(suppressInput){
   if(!h){suppressInput=false;previousKeys=0;}
   return ACT_NONE;
 }
 int action=ACT_NONE;
 bool changed=(down||up)!=0;
 if(up&B_SELECT)toggleCircle();

 if(down&B_TOUCH){
   curX=startX=prevX=in->tx;curY=startY=prevY=in->ty;
   touchTarget=hit(in->tx,in->ty);
   touchStart=nowMs;touchMoved=false;maxTouchDist=0;
   if(touchTarget==T_PAD)addRipple(in->tx,in->ty);
   bottomDirty=true;
 }
 if((h&B_TOUCH)&&touchTarget==T_PAD){
   curX=in->tx;curY=in->ty;
   int ax=curX-startX,ay=curY-startY,dist=ax*ax+ay*ay;
   if(dist>maxTouchDist)maxTouchDist=dist;
   int dx=0,dy=0;
   if(!touchMoved){
     if(dist>=4){touchMoved=true;dx=ax;dy=ay;}
   }else{dx=curX-prevX;dy=curY-prevY;}
   if(touchMoved){prevX=curX;prevY=curY;}
   if(dx||dy){
     moveX+=dx*sensValues[sensitivity];
     moveY+=dy*sensValues[sensitivity];
     changed=true;bottomDirty=true;
   }
 }

 uint8_t b=0,k=0;
 if((h&(B_L|B_A))||((h&B_TOUCH)&&touchTarget==T_LEFT))b|=1;
 if((h&(B_R|B_B))||((h&B_TOUCH)&&touchTarget==T_RIGHT))b|=2;
 if(h&B_UP)k|=1;
 if(h&B_DOWN)k|=2;
 if(h&B_LEFT)k|=4;
 if(h&B_RIGHT)k|=8;
 if(h&B_Y)k|=16;
 setState(b,k);

 float scale=clampf(dt*60.0f,.25f,3.0f);
 float cx=axisCurve((float)in->cx,20,150);
 float cy=axisCurve((float)in->cy,20,150);
 float sy=axisCurve((float)in->sy,20,145);
 float wheel=sy*42.0f*scale;
 if(!circleScroll){
   float fine=sensitivity==0?2.2f:sensitivity==1?3.5f:5.0f;
   moveX+=cx*fine*scale;moveY-=cy*fine*scale;
 }else wheel+=cy*30.0f*scale;
 if(h&B_ZL)wheel+=28.0f*scale;
 if(h&B_ZR)wheel-=28.0f*scale;
 wheelAcc+=wheel;

 int dx=takeInt(&moveX),dy=takeInt(&moveY),dw=takeInt(&wheelAcc);
 if(dx||dy||dw){
   uint8_t p[6];
   put16(p,(uint16_t)(int16_t)dx);
   put16(p+2,(uint16_t)(int16_t)dy);
   put16(p+4,(uint16_t)(int16_t)dw);
   emit(P_MOVE,p,6);
   lastDx=dx;lastDy=dy;lastWheel=dw;changed=true;
 }

 if(up&B_TOUCH){
   if(touchTarget==T_PAD){
     if(nowMs-touchStart<180&&maxTouchDist<36){click(0);notify("Left click");}
   }else if(touchTarget==T_KB)action=ACT_KB;
   else if(touchTarget==T_IP)action=ACT_IP;
   else if(touchTarget==T_PASS)action=ACT_PASS;
   else if(touchTarget==T_SENS){
     sensitivity=(sensitivity+1)%3;configDirty=true;topDirty=true;
   }else if(touchTarget==T_MIDDLE){click(2);notify("Middle click");}
   else if(touchTarget==T_MODE)toggleCircle();
   touchTarget=T_NONE;bottomDirty=true;
 }
 if(changed)lastInputMs=nowMs;
 if(down&B_X)action=ACT_KB;
 return action;
}

static void ring(Canvas *c,int cx,int cy,float radius,Color col,int alpha){
 int r=(int)ceilf(radius+2);
 for(int y=cy-r;y<=cy+r;y++)for(int x=cx-r;x<=cx+r;x++){
   if(!inside(x,y,PAD_X+2,PAD_Y+2,PAD_W-4,PAD_H-4))continue;
   float d=sqrtf((float)((x-cx)*(x-cx)+(y-cy)*(y-cy)));
   float edge=clampf(1.5f-fabsf(d-radius),0,1);
   if(edge>0)blend(c,x,y,col,(int)(alpha*edge));
 }
}
static void fitText(Canvas *c,int f,int x,int y,int maxw,Color col,const char *s){
 char b[188];snprintf(b,sizeof b,"%s",s);
 size_t n=strlen(b);
 if(textw(f,b)>maxw){
   while(n>0){
     b[--n]=0;
     char tmp[192];if(n>180)n=180;memcpy(tmp,b,n);memcpy(tmp+n,"...",4);
     if(textw(f,tmp)<=maxw){memcpy(b,tmp,n+4);break;}
   }
 }
 text(c,f,x,y,col,b);
}

static void drawTop(void){
 Canvas *c=&top;char b[180];
 rect(c,0,0,400,240,BG);
 text(c,F_BOLD,10,9,WHITE,"REMOTE MOUSE 3DS");
 FMT(b,"SENSITIVITY  %s",sensNames[sensitivity]);
 roundrect(c,278,4,114,20,5,PANEL2);
 center(c,F_SMALL,335,10,TEAL,b);

 bool on=connection==CONNECTED;
 card(c,8,30,384,55);
 Color status=on?EMERALD:GOLD;
 roundrect(c,18,42,8,8,4,status);
 if(on)FMT(b,"CONNECTED TO %s",pcName);
 else FMT(b,"SEARCHING FOR PC...");
 fitText(c,F_MED,33,38,348,status,b);
 if(on)FMT(b,"PC IP  %s     Remote Mouse %d     %s",pcIp,RM_OFFICIAL_PORT,manualIp[0]?"MANUAL":"AUTO");
 else if(manualIp[0])FMT(b,"Trying saved PC IP  %s     Remote Mouse %d",manualIp,RM_OFFICIAL_PORT);
 else FMT(b,"Open Remote Mouse on your PC, or tap IP below");
 fitText(c,F_BODY,18,66,362,MUTED,b);

 bool active=packetCount&&nowMs>=lastPacketMs&&nowMs-lastPacketMs<180;
 roundrect(c,10,94,7,7,3,active?TEAL:BORDER);
 if(notice[0]&&nowMs<noticeUntil)fitText(c,F_BODY,23,93,245,WHITE,notice);
 else if(lastInputMs&&nowMs>=lastInputMs&&nowMs-lastInputMs<500){
   FMT(b,"INPUT  X %+d   Y %+d   WHEEL %+d",lastDx,lastDy,lastWheel);
   text(c,F_BODY,23,93,MUTED,b);
 }else text(c,F_BODY,23,93,MUTED,on?"Ready for input":"Waiting for connection");
 FMT(b,"PACKETS  %lu",(unsigned long)packetCount);
 right(c,F_SMALL,390,94,DIM,b);

 card(c,8,111,384,122);
 static const char *leftKey[]={"L / A","R / B","Tap","D-Pad","X","Y"};
 static const char *leftVal[]={"Left click / hold to drag","Right click","Left click","Arrow keys","Type text","Enter"};
 static const char *rightKey[]={"ZL / ZR","C-Stick","Circle Pad","SELECT","START+SEL"};
 const char *rightVal[]={"Scroll up / down","Scroll",circleScroll?"Scroll":"Fine aim","Switch Circle Pad","Exit"};
 for(int i=0;i<6;i++){
   int y=120+i*18;
   text(c,F_SMALL,17,y,TEAL,leftKey[i]);
   text(c,F_BODY,65,y-1,WHITE,leftVal[i]);
 }
 for(int i=0;i<5;i++){
   int y=120+i*18;
   text(c,F_SMALL,218,y,TEAL,rightKey[i]);
   text(c,F_BODY,278,y-1,WHITE,rightVal[i]);
 }
 text(c,F_SMALL,218,210,MUTED,"Password: tap bottom status");
}

static Canvas bottomCache={.w=320};
static bool cacheReady=false;
static void drawBottom(void){
 Canvas *c=&bottom;
 if(!cacheReady){
   Canvas *k=&bottomCache;
   rect(k,0,0,320,240,BG);
   roundrect(k,PAD_X,PAD_Y,PAD_W,PAD_H,7,BORDER);
   roundrect(k,PAD_X+1,PAD_Y+1,PAD_W-2,PAD_H-2,6,0x111923);
   for(int y=PAD_Y+12;y<PAD_Y+PAD_H-6;y+=16)
     for(int x=PAD_X+8;x<PAD_X+PAD_W-6;x+=16)
       k->px[y*400+x]=0x2A3949;
   int cx=160,cy=PAD_Y+PAD_H/2;
   rect(k,cx-12,cy,25,1,0x3C5063);
   rect(k,cx,cy-12,1,25,0x3C5063);
   center(k,F_BOLD,160,PAD_Y+12,0x71869A,"TOUCHPAD");
   center(k,F_SMALL,160,PAD_Y+PAD_H-15,0x71869A,"Drag to move   |   Tap to click");
   cacheReady=true;
 }
 memcpy(c,&bottomCache,sizeof *c);
 text(c,F_SMALL,10,5,authBlocked?GOLD:connection==CONNECTED?TEAL:GOLD,authBlocked?"PASSWORD":connection==CONNECTED?"CONNECTED":"SEARCHING");
 roundrect(c,105,1,97,14,4,PANEL2);
 center(c,F_SMALL,153,4,WHITE,"MIDDLE CLICK");
 roundrect(c,207,1,105,14,4,PANEL2);
 center(c,F_SMALL,259,4,WHITE,circleScroll?"CIRCLE: SCROLL":"CIRCLE: AIM");

 for(int i=0;i<4;i++){
   Ripple *r=&ripples[i];
   if(!r->active)continue;
   uint64_t age=nowMs-r->start;
   if(age>=450){r->active=false;continue;}
   float t=age/450.0f;
   ring(c,r->x,r->y,5+23*t,TEAL,(int)(210*(1-t)));
 }
 if(touchTarget==T_PAD){
   ring(c,curX,curY,7,TEAL,230);
   for(int y=-3;y<=3;y++)for(int x=-3;x<=3;x++)
     if(x*x+y*y<=9&&inside(curX+x,curY+y,PAD_X+2,PAD_Y+2,PAD_W-4,PAD_H-4))
       blend(c,curX+x,curY+y,TEAL,220);
 }
 const char *labels[]={"L-CLK","R-CLK","KB",sensNames[sensitivity],"IP"};
 for(int i=0;i<5;i++){
   bool pressed=touchTarget==T_LEFT+i;
   if(i==0&&(buttons&1))pressed=true;
   if(i==1&&(buttons&2))pressed=true;
   roundrect(c,barX(i),BAR_Y,58,BAR_H,5,pressed?0x247C78:PANEL2);
   center(c,F_BOLD,barX(i)+29,BAR_Y+9,WHITE,labels[i]);
 }
}
#ifdef HOST_PREVIEW
static void render(void){drawTop();drawBottom();}
#endif



#ifndef HOST_PREVIEW
#ifndef HOST_NET
#include <3ds.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <unistd.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define SOC_SIZE 0x100000
#ifndef CONFIG_PATH
#define CONFIG_PATH "sdmc:/3ds/remote-mouse/config.txt"
#endif

enum { TCP_NONE,TCP_CONNECTING,TCP_BANNER,TCP_AUTH,TCP_READY };
static u32 *socBuffer;
static bool socReady;
#ifndef HOST_NET
static bool irReady;
#endif
static int sock=-1,tcp=-1,discovery[2]={-1,-1};
static int tcpState=TCP_NONE;
static struct sockaddr_in peer;
static uint64_t lastHeartbeat,lastReceived,lastNetTry,handshakeStart,retryAt;
static uint64_t keyRepeat[5],lastTextMs,lastScrollMs;
static char rx[1024],deferredText[1024];
static size_t rxLen,textOffset;
static int scrollRemainder;
static uint8_t sentButtons,sentKeys;
static bool sessionPassword;

static uint64_t clockMs(void){return svcGetSystemTick()/(SYSCLOCK_ARM11/1000);}
static struct sockaddr_in address(uint32_t ip,int port){
 struct sockaddr_in a;memset(&a,0,sizeof a);
 a.sin_family=AF_INET;a.sin_port=htons((uint16_t)port);a.sin_addr.s_addr=ip;
 return a;
}
static bool nonblock(int fd){
 int flags=fcntl(fd,F_GETFL,0);
 return flags>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)>=0;
}
static void resetConnection(void){
 if(tcp>=0){close(tcp);tcp=-1;}
 tcpState=TCP_NONE;connection=DISCONNECTED;
 rxLen=0;rx[0]=0;buttons=keys=0;sentButtons=sentKeys=0;
 moveX=moveY=wheelAcc=0;scrollRemainder=0;
 memset(keyRepeat,0,sizeof keyRepeat);
 pcName[0]=pcIp[0]=0;
 retryAt=nowMs+1200;
 topDirty=bottomDirty=true;
}
static bool sendTcp(const char *data,size_t len){
 if(tcp<0)return false;
 ssize_t n=send(tcp,data,len,MSG_DONTWAIT);
 if(n!=(ssize_t)len)return false;
 packetCount++;lastPacketMs=nowMs;
 return true;
}
static bool sendOfficial(const char *data){
 if(connection!=CONNECTED||sock<0)return false;
 char packet[1200];
 int n=snprintf(packet,sizeof packet,"%s%s",sessionPassword?passwordHash:"",data);
 if(n<0||(size_t)n>=sizeof packet)return false;
 ssize_t sent=sendto(sock,packet,(size_t)n,MSG_DONTWAIT,(struct sockaddr*)&peer,sizeof peer);
 if(sent==n){packetCount++;lastPacketMs=nowMs;return true;}
 return false;
}
static const char *arrowNames[]={"UP","DOWN","LEFT","RIGHT","RTN"};
static void sendSpecial(const char *name){
 char p[64];
 if(officialKey(p,sizeof p,name)>0)sendOfficial(p);
}
static void sendMouse(const char *payload){
 char p[96];
 if(officialFrame(p,sizeof p,"mos",payload)>0)sendOfficial(p);
}
static void sendButton(int b,bool down){
 if(b<0||b>2)return;
 char p[16];
 snprintf(p,sizeof p,"R %c %c","lrm"[b],down?'d':'u');
 sendMouse(p);
}
static int16_t read16(const uint8_t *p){return (int16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));}

static void emit(int type,const void *payload,size_t len){
 if(connection!=CONNECTED)return;
 const uint8_t *p=(const uint8_t*)payload;
 if(type==P_MOVE&&len==6){
   int dx=read16(p),dy=read16(p+2),wheel=read16(p+4);
   if(dx||dy){
     char m[48];snprintf(m,sizeof m,"m %d %d",dx,dy);sendMouse(m);
   }
   if(wheel){
     if((scrollRemainder>0&&wheel<0)||(scrollRemainder<0&&wheel>0))scrollRemainder=0;
     /* The documented official commands include arrow keys. Use those for
        scrolling because the official mouse-wheel command is not documented. */
     if(!lastScrollMs||nowMs-lastScrollMs>250){
       sendSpecial(wheel>0?"UP":"DOWN");
       scrollRemainder=0;
     }else{
       scrollRemainder+=wheel;
       if(abs(scrollRemainder)>=120){
         sendSpecial(scrollRemainder>0?"UP":"DOWN");
         scrollRemainder%=120;
       }
     }
     lastScrollMs=nowMs;
   }
 }else if(type==P_STATE&&len==2){
   uint8_t b=p[0],k=p[1];
   for(int i=0;i<3;i++){
     uint8_t bit=(uint8_t)(1u<<i);
     if((b^sentButtons)&bit)sendButton(i,(b&bit)!=0);
   }
   for(int i=0;i<5;i++){
     uint8_t bit=(uint8_t)(1u<<i);
     if((k&bit)&&!(sentKeys&bit)){
       sendSpecial(arrowNames[i]);
       keyRepeat[i]=nowMs+450;
     }else if(!(k&bit))keyRepeat[i]=0;
   }
   sentButtons=b;sentKeys=k;
 }else if(type==P_CLICK&&len==1){
   int b=p[0];
   if(b<3&&!(sentButtons&(1u<<b))){
     sendButton(b,true);sendButton(b,false);
   }
 }
}
static void disconnectPeer(void){
 if(connection==CONNECTED){
   for(int i=0;i<3;i++)if(sentButtons&(1u<<i))sendButton(i,false);
 }
 resetConnection();
 retryAt=0;
}

static bool validIp(const char *s){
 int parts=0;
 const char *p=s;
 unsigned first=0;
 while(*p){
   if(parts>=4||*p<'0'||*p>'9')return false;
   unsigned v=0;int digits=0;
   while(*p>='0'&&*p<='9'){
     v=v*10+(unsigned)(*p-'0');
     if(++digits>3||v>255)return false;
     p++;
   }
   if(parts==0)first=v;
   parts++;
   if(*p=='.'){
     p++;
     if(!*p)return false;
   }else if(*p)return false;
 }
 return parts==4&&first>0&&first<224;
}
static void trim(char *s){
 size_t n=strlen(s);
 while(n&&(s[n-1]=='\r'||s[n-1]=='\n'||s[n-1]==' '||s[n-1]=='\t'))s[--n]=0;
 size_t start=0;
 while(s[start]==' '||s[start]=='\t')start++;
 if(start)memmove(s,s+start,strlen(s+start)+1);
}
static void loadConfig(void){
 FILE *f=fopen(CONFIG_PATH,"r");
 if(!f)return;
 char line[128];
 while(fgets(line,sizeof line,f)){
   trim(line);
   if(!strncmp(line,"ip=",3)){
     if(validIp(line+3))strcpy(manualIp,line+3);
   }else if(!strncmp(line,"sensitivity=",12)){
     int v=atoi(line+12);
     if(v>=0&&v<=2)sensitivity=v;
   }else if(!strncmp(line,"circle=",7)){
     circleScroll=!strcmp(line+7,"scroll");
   }else if(!strncmp(line,"password_md5=",13)){
     const char *v=line+13;
     bool ok=strlen(v)==32;
     for(int i=0;ok&&i<32;i++)if(!isxdigit((unsigned char)v[i]))ok=false;
     if(ok)strcpy(passwordHash,v);
     else passwordHash[0]=0;
   }else if(validIp(line)){
     strcpy(manualIp,line);
   }
 }
 fclose(f);
}
static void saveConfig(void){
 mkdir("sdmc:/3ds",0777);
 mkdir("sdmc:/3ds/remote-mouse",0777);
 FILE *f=fopen(CONFIG_PATH,"w");
 bool ok=false;
 if(f){
   int n=fprintf(f,"ip=%s\nsensitivity=%d\ncircle=%s\npassword_md5=%s\n",manualIp,sensitivity,circleScroll?"scroll":"aim",passwordHash);
   ok=n>0;
   if(fclose(f)!=0)ok=false;
 }
 if(!ok)notify("Could not save settings to SD card");
 configDirty=false;
}


static void closeNetwork(void){
 if(tcp>=0){close(tcp);tcp=-1;}
 if(sock>=0){close(sock);sock=-1;}
 for(int i=0;i<2;i++)if(discovery[i]>=0){close(discovery[i]);discovery[i]=-1;}
 if(socReady){socExit();socReady=false;}
 free(socBuffer);socBuffer=NULL;
}
static bool openNetwork(void){
 lastNetTry=nowMs;
 if(!socReady){
   socBuffer=(u32*)memalign(0x1000,SOC_SIZE);
   if(!socBuffer)return false;
   if(R_FAILED(socInit(socBuffer,SOC_SIZE))){free(socBuffer);socBuffer=NULL;return false;}
   socReady=true;
 }
 sock=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
 if(sock<0)return false;
 struct sockaddr_in local=address(htonl(INADDR_ANY),0);
 if(bind(sock,(struct sockaddr*)&local,sizeof local)<0||!nonblock(sock)){
   close(sock);sock=-1;return false;
 }
 const int ports[2]={RM_DISCOVERY_PORT_1,RM_DISCOVERY_PORT_2};
 for(int i=0;i<2;i++){
   discovery[i]=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
   if(discovery[i]<0)continue;
   local=address(htonl(INADDR_ANY),ports[i]);
   if(bind(discovery[i],(struct sockaddr*)&local,sizeof local)<0||!nonblock(discovery[i])){
     close(discovery[i]);discovery[i]=-1;
   }
 }
 return true;
}

static void flushDeferred(void){
 if(connection!=CONNECTED||!deferredText[0])return;
 if(lastTextMs&&nowMs-lastTextMs<20)return;
 const unsigned char *s=(const unsigned char*)deferredText;
 unsigned char c=s[textOffset++];
 uint32_t cp=c;int extra=0;
 if((c&0xe0)==0xc0){cp=c&0x1f;extra=1;}
 else if((c&0xf0)==0xe0){cp=c&0x0f;extra=2;}
 else if((c&0xf8)==0xf0){cp=c&0x07;extra=3;}
 else if(c>=0x80)cp=0xfffd;
 for(int i=0;i<extra;i++){
   if((s[textOffset]&0xc0)!=0x80){cp=0xfffd;break;}
   cp=(cp<<6)|(s[textOffset++]&0x3f);
 }
 if(!(c=='\n'&&textOffset>=2&&s[textOffset-2]=='\r')){
   char p[64];
   if(cp!=0xfffd&&officialChar(p,sizeof p,cp)>0)sendOfficial(p);
 }
 lastTextMs=nowMs;
 if(!deferredText[textOffset]){
   deferredText[0]=0;textOffset=0;
   notify("Text sent to PC");
 }
}

static void failConnection(const char *message){
 resetConnection();
 clearInput();
 notify(message);
}
static void startConnection(uint32_t ip,const char *name){
 tcp=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
 if(tcp<0){retryAt=nowMs+1200;return;}
 if(!nonblock(tcp)){failConnection("Could not open connection");return;}
 peer=address(ip,RM_OFFICIAL_PORT);
 snprintf(pcIp,sizeof pcIp,"%s",inet_ntoa(peer.sin_addr));
 snprintf(pcName,sizeof pcName,"%s",name&&name[0]?name:pcIp);
 connection=HANDSHAKE;tcpState=TCP_CONNECTING;
 handshakeStart=nowMs;rxLen=0;sessionPassword=false;
 int rc=connect(tcp,(struct sockaddr*)&peer,sizeof peer);
 if(rc==0)tcpState=TCP_BANNER;
 else if(errno!=EINPROGRESS&&errno!=EWOULDBLOCK&&errno!=EALREADY&&errno!=EINTR){
   failConnection("PC unavailable; retrying");return;
 }
 topDirty=true;
}
static void connectedReady(void){
 connection=CONNECTED;tcpState=TCP_READY;
 lastReceived=lastHeartbeat=nowMs;
 sentButtons=sentKeys=0;
 clearInput();
 notify("Connected to Remote Mouse");
}

static void updateNetwork(void){
 if(sock<0){
   if(nowMs-lastNetTry>=2000)openNetwork();
   if(sock<0)return;
 }

 /* Drain discovery announcements even while connected. */
 for(int i=0;i<2;i++){
   if(discovery[i]<0)continue;
   for(int n=0;n<8;n++){
     char data[256],name[128];
     struct sockaddr_in from;memset(&from,0,sizeof from);
     socklen_t flen=sizeof from;
     ssize_t got=recvfrom(discovery[i],data,sizeof data,MSG_DONTWAIT,(struct sockaddr*)&from,&flen);
     if(got<0)break;
     if(connection!=DISCONNECTED||manualIp[0]||authBlocked||nowMs<retryAt)continue;
     if(parseDiscovery(data,(size_t)got,name,sizeof name))
       startConnection(from.sin_addr.s_addr,name);
   }
 }

 if(connection==DISCONNECTED){
   if(manualIp[0]&&!authBlocked&&nowMs>=retryAt)
     startConnection(inet_addr(manualIp),"");
   return;
 }

 if(tcpState==TCP_CONNECTING){
   struct pollfd p={.fd=tcp,.events=POLLOUT,.revents=0};
   int rc=poll(&p,1,0);
   if(rc>0){
     int err=0;socklen_t len=sizeof err;
     if(getsockopt(tcp,SOL_SOCKET,SO_ERROR,&err,&len)<0||err||(p.revents&(POLLERR|POLLHUP|POLLNVAL))){
       failConnection("PC unavailable; retrying");return;
     }
     if(p.revents&POLLOUT)tcpState=TCP_BANNER;
   }
 }

 if(tcpState!=TCP_CONNECTING){
   if(rxLen>=sizeof(rx)-1){failConnection("Unexpected response from PC");return;}
   ssize_t n=recv(tcp,rx+rxLen,sizeof(rx)-1-rxLen,MSG_DONTWAIT);
   if(n>0){
     rxLen+=(size_t)n;rx[rxLen]=0;
   }else if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)){
     failConnection("Connection lost; reconnecting");return;
   }
 }

 if(tcpState==TCP_BANNER){
   bool required=false;
   int parsed=parseBanner(rx,rxLen,&required);
   if(parsed<0){failConnection("Unsupported Remote Mouse server response");return;}
   if(parsed==1){
     rxLen=0;
     if(!required)connectedReady();
     else if(!passwordHash[0]){
       authBlocked=true;passwordPrompt=true;
       resetConnection();
       notify("Enter your Remote Mouse password");
       return;
     }else{
       char token[33],msg[64];
       authToken(passwordHash,token);
       snprintf(msg,sizeof msg,"cin036%s 240",token);
       sessionPassword=true;
       if(!sendTcp(msg,strlen(msg))){failConnection("Could not send password");return;}
       tcpState=TCP_AUTH;
     }
   }
 }else if(tcpState==TCP_AUTH){
   if(strstr(rx,"success")){
     rxLen=0;connectedReady();
   }else if(strstr(rx,"fail")){
     passwordHash[0]=0;saveConfig();
     authBlocked=true;passwordPrompt=true;
     resetConnection();
     notify("Incorrect password; try again");
     return;
   }
 }else if(tcpState==TCP_READY&&rxLen){
   if(rxLen>=3){
     if(strstr(rx,"hb1"))lastReceived=nowMs;
     rxLen=0;
   }
 }

 if(connection==HANDSHAKE&&nowMs-handshakeStart>3000){
   failConnection("PC did not respond; retrying");return;
 }
 if(connection==CONNECTED){
   if(nowMs-lastReceived>7000){
     failConnection("Connection lost; reconnecting");return;
   }
   if(nowMs-lastHeartbeat>=2000){
     lastHeartbeat=nowMs;
     if(!sendTcp("hb1",3)){failConnection("Connection lost; reconnecting");return;}
   }
   for(int i=0;i<4;i++){
     if((sentKeys&(1u<<i))&&keyRepeat[i]&&nowMs>=keyRepeat[i]){
       sendSpecial(arrowNames[i]);keyRepeat[i]=nowMs+80;
     }
   }
   flushDeferred();
 }
}

static void aptCallback(APT_HookType hook,void *param){
 (void)param;
 nowMs=clockMs();
 if(hook==APTHOOK_ONSUSPEND||hook==APTHOOK_ONSLEEP||hook==APTHOOK_ONEXIT){
   clearInput();disconnectPeer();
 }else if(hook==APTHOOK_ONRESTORE||hook==APTHOOK_ONWAKEUP){
   resetConnection();closeNetwork();openNetwork();
   retryAt=0;clearInput();
 }
}

#ifndef HOST_NET
static void present(Canvas *c,gfxScreen_t screen){
 u8 *fb=gfxGetFramebuffer(screen,GFX_LEFT,NULL,NULL);
 if(!fb)return;
 for(int x=0;x<c->w;x++){
   u8 *p=fb+x*240*3;
   for(int y=239;y>=0;y--){
     Color col=c->px[y*400+x];
     *p++=(u8)(col&255);
     *p++=(u8)((col>>8)&255);
     *p++=(u8)((col>>16)&255);
   }
 }
}


static void openPassword(void){
 clearInput();
 passwordPrompt=false;
 SwkbdState kb;
 swkbdInit(&kb,SWKBD_TYPE_NORMAL,2,100);
 swkbdSetButton(&kb,SWKBD_BUTTON_LEFT,"Cancel",false);
 swkbdSetButton(&kb,SWKBD_BUTTON_RIGHT,"Save",true);
 swkbdSetValidation(&kb,SWKBD_ANYTHING,0,0);
 swkbdSetPasswordMode(&kb,SWKBD_PASSWORD_HIDE);
 swkbdSetHintText(&kb,"Remote Mouse password; blank to clear");
 swkbdSetFeatures(&kb,SWKBD_DARKEN_TOP_SCREEN|SWKBD_ALLOW_HOME|SWKBD_ALLOW_POWER);
 char buf[512]={0};
 SwkbdButton result=swkbdInputText(&kb,buf,sizeof buf);
 nowMs=clockMs();clearInput();
 if(result==SWKBD_BUTTON_RIGHT){
   disconnectPeer();
   if(buf[0])md5hex(buf,passwordHash);
   else passwordHash[0]=0;
   authBlocked=false;
   saveConfig();
   notify(buf[0]?"Password saved; connecting":"Password cleared");
 }else if(authBlocked){
   notify("Tap PASSWORD on the bottom screen to retry");
 }
 memset(buf,0,sizeof buf);
 topDirty=bottomDirty=true;
}

static void openKeyboard(bool ipMode){
 if(!ipMode&&deferredText[0]){
   notify("Previous text is waiting for a connection");
   return;
 }
 clearInput();
 SwkbdState kb;
 swkbdInit(&kb,SWKBD_TYPE_NORMAL,2,ipMode?15:200);
 swkbdSetButton(&kb,SWKBD_BUTTON_LEFT,"Cancel",false);
 swkbdSetButton(&kb,SWKBD_BUTTON_RIGHT,ipMode?"Save":"Send",true);
 swkbdSetValidation(&kb,ipMode?SWKBD_ANYTHING:SWKBD_NOTEMPTY,0,0);
 swkbdSetHintText(&kb,ipMode?"PC IPv4 address; leave blank for auto":"Text to type on your PC");
 swkbdSetFeatures(&kb,SWKBD_DARKEN_TOP_SCREEN|SWKBD_ALLOW_HOME|SWKBD_ALLOW_POWER|
                      (ipMode?0:SWKBD_MULTILINE));
 if(ipMode&&manualIp[0])swkbdSetInitialText(&kb,manualIp);
 char buf[1024]={0};
 SwkbdButton result=swkbdInputText(&kb,buf,sizeof buf);
 nowMs=clockMs();
 clearInput();

 if(result==SWKBD_BUTTON_RIGHT){
   if(ipMode){
     trim(buf);
     if(!buf[0]||!strcmp(buf,"auto")||!strcmp(buf,"AUTO")){
       disconnectPeer();authBlocked=false;manualIp[0]=0;saveConfig();
       notify("Automatic discovery enabled");
     }else if(validIp(buf)){
       disconnectPeer();authBlocked=false;
       snprintf(manualIp,sizeof manualIp,"%s",buf);
       saveConfig();notify("PC IP saved");
     }else notify("Invalid IPv4 address");
   }else{
     size_t j=0;
     for(size_t i=0;buf[i];i++){
       unsigned char ch=(unsigned char)buf[i];
       if((ch>=32&&ch!=127)||ch=='\n'||ch=='\r'||ch=='\t')buf[j++]=(char)ch;
     }
     buf[j]=0;
     snprintf(deferredText,sizeof deferredText,"%s",buf);
   }
 }
 updateNetwork();
 flushDeferred();
 if(deferredText[0])notify(connection==CONNECTED?"Sending text to PC":"Text will be sent when PC reconnects");
 topDirty=bottomDirty=true;
}

int main(void){
 gfxInitDefault();
 gfxSet3D(false);
 osSetSpeedupEnable(true);
 irReady=R_SUCCEEDED(irrstInit());
 loadConfig();
 nowMs=clockMs();
 openNetwork();
 aptHookCookie cookie;
 aptHook(&cookie,aptCallback,NULL);

 uint64_t previous=nowMs,lastTop=0;
 bool running=true;
 while(running&&aptMainLoop()){
   gspWaitForVBlank();
   nowMs=clockMs();
   float dt=(nowMs-previous)/1000.0f;
   previous=nowMs;
   updateNetwork();

   hidScanInput();
   Input in={0};
   in.held=hidKeysHeld();
   if(irReady){
     irrstScanInput();
     in.held|=irrstKeysHeld()&(KEY_ZL|KEY_ZR);
     circlePosition cs={0};irrstCstickRead(&cs);
     in.sx=cs.dx;in.sy=cs.dy;
   }
   in.held&=B_A|B_B|B_SELECT|B_START|B_RIGHT|B_LEFT|B_UP|B_DOWN|
            B_R|B_L|B_X|B_Y|B_ZL|B_ZR|B_TOUCH;
   if(in.held&B_TOUCH){
     touchPosition t={0};hidTouchRead(&t);
     in.tx=t.px;in.ty=t.py;
   }
   circlePosition cp={0};hidCircleRead(&cp);
   in.cx=cp.dx;in.cy=cp.dy;

   int action=processInput(&in,dt);
   if(configDirty)saveConfig();
   if(action==ACT_EXIT){running=false;break;}
   if(action==ACT_KB||action==ACT_IP||action==ACT_PASS){
     if(action==ACT_PASS)openPassword();
     else openKeyboard(action==ACT_IP);
     previous=clockMs();
   }
   if(passwordPrompt){
     openPassword();
     previous=clockMs();
   }

   bool rippleActive=false;
   for(int i=0;i<4;i++)if(ripples[i].active)rippleActive=true;
   bool drawB=bottomDirty||rippleActive;
   bool drawT=topDirty||nowMs-lastTop>=100;
   if(drawB){drawBottom();present(&bottom,GFX_BOTTOM);bottomDirty=false;}
   if(drawT){drawTop();present(&top,GFX_TOP);topDirty=false;lastTop=nowMs;}
   if(drawB||drawT){
     gfxFlushBuffers();
     if(drawB)gfxScreenSwapBuffers(GFX_BOTTOM,false);
     if(drawT)gfxScreenSwapBuffers(GFX_TOP,false);
   }
 }

 nowMs=clockMs();
 clearInput();
 disconnectPeer();
 if(configDirty)saveConfig();
 aptUnhook(&cookie);
 closeNetwork();
 if(irReady)irrstExit();
 gfxExit();
 return 0;
}
#endif /* HOST_NET */
#endif
