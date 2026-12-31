#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
typedef uint32_t u32;
#define R_FAILED(x) ((x)<0)
static int socInit(u32 *p,u32 n){(void)p;(void)n;return 0;}
static int socExit(void){return 0;}
static uint64_t svcGetSystemTick(void){
 struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
 return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
}
#define SYSCLOCK_ARM11 1000000
typedef enum {APTHOOK_ONSUSPEND,APTHOOK_ONRESTORE,APTHOOK_ONSLEEP,APTHOOK_ONWAKEUP,APTHOOK_ONEXIT} APT_HookType;
#define HOST_NET
#include "source/main.c"

static void pump(int ms){
 uint64_t end=clockMs()+(uint64_t)ms;
 do{
   nowMs=clockMs();updateNetwork();usleep(3000);
 }while(clockMs()<end);
}
static void frame(Input *in){
 nowMs=clockMs();processInput(in,1.0f/60.0f);pump(12);
}
int main(void){
 nowMs=clockMs();
 loadConfig();
 if(!openNetwork())return 2;
 char line[1200];
 while(fgets(line,sizeof line,stdin)){
   line[strcspn(line,"\r\n")]=0;
   Input in={0};
   nowMs=clockMs();
   if(!strcmp(line,"state")){
     printf("%d %d %d %s\n",connection,authBlocked,passwordPrompt,pcName);
   }else if(!strncmp(line,"pump ",5)){
     pump(atoi(line+5));puts("ok");
   }else if(!strncmp(line,"wait ",5)){
     int wanted=atoi(line+5);uint64_t end=clockMs()+4000;
     while(connection!=wanted&&clockMs()<end)pump(10);
     printf("%d\n",connection);
   }else if(!strncmp(line,"manual ",7)){
     disconnectPeer();authBlocked=false;
     if(!strcmp(line+7,"auto"))manualIp[0]=0;
     else snprintf(manualIp,sizeof manualIp,"%.15s",line+7);
     saveConfig();puts("ok");
   }else if(!strncmp(line,"password ",9)){
     disconnectPeer();authBlocked=false;passwordPrompt=false;
     if(!strcmp(line+9,"-"))passwordHash[0]=0;
     else md5hex(line+9,passwordHash);
     saveConfig();puts("ok");
   }else if(!strcmp(line,"load")){
     manualIp[0]=0;passwordHash[0]=0;loadConfig();
     printf("%s %s\n",manualIp,passwordHash);
   }else if(!strncmp(line,"input ",6)){
     unsigned held=0;
     sscanf(line+6,"%u %d %d %d %d %d",&held,&in.tx,&in.ty,&in.cx,&in.cy,&in.sy);
     in.held=held;frame(&in);puts("ok");
   }else if(!strncmp(line,"text ",5)){
     snprintf(deferredText,sizeof deferredText,"%s",line+5);textOffset=0;puts("ok");
   }else if(!strcmp(line,"circle")){
     circleScroll=!circleScroll;puts("ok");
   }else if(!strcmp(line,"disconnect")){
     clearInput();disconnectPeer();puts("ok");
   }else if(!strcmp(line,"quit"))break;
   else puts("unknown");
   fflush(stdout);
 }
 clearInput();disconnectPeer();closeNetwork();
 return 0;
}
