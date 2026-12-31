#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>

#ifndef RM_OFFICIAL_PORT
#define RM_OFFICIAL_PORT 1978
#endif
#ifndef RM_DISCOVERY_PORT_1
#define RM_DISCOVERY_PORT_1 2007
#endif
#ifndef RM_DISCOVERY_PORT_2
#define RM_DISCOVERY_PORT_2 2008
#endif

static inline uint32_t md5rot(uint32_t x,unsigned n){return (x<<n)|(x>>(32-n));}
static inline void md5hex(const char *input,char out[33]){
 static const uint32_t K[64]={0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u};
 static const uint8_t S[64]={7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21};
 uint32_t h[4]={0x67452301u,0xefcdab89u,0x98badcfeu,0x10325476u};
 size_t len=strlen(input),total=((len+8)/64+1)*64;
 for(size_t off=0;off<total;off+=64){
   uint8_t block[64]={0};
   for(size_t j=0;j<64;j++){
     size_t p=off+j;
     if(p<len)block[j]=(uint8_t)input[p];
     else if(p==len)block[j]=0x80;
   }
   if(off+64==total){
     uint64_t bits=(uint64_t)len*8;
     for(int j=0;j<8;j++)block[56+j]=(uint8_t)(bits>>(8*j));
   }
   uint32_t w[16];
   for(int j=0;j<16;j++)w[j]=(uint32_t)block[j*4]|((uint32_t)block[j*4+1]<<8)|
       ((uint32_t)block[j*4+2]<<16)|((uint32_t)block[j*4+3]<<24);
   uint32_t a=h[0],b=h[1],c=h[2],d=h[3];
   for(int i=0;i<64;i++){
     uint32_t f;int g;
     if(i<16){f=(b&c)|((~b)&d);g=i;}
     else if(i<32){f=(d&b)|((~d)&c);g=(5*i+1)%16;}
     else if(i<48){f=b^c^d;g=(3*i+5)%16;}
     else{f=c^(b|(~d));g=(7*i)%16;}
     uint32_t t=d;d=c;c=b;
     b=b+md5rot(a+f+K[i]+w[g],S[i]);a=t;
   }
   h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;
 }
 for(int i=0;i<16;i++)snprintf(out+i*2,3,"%02x",(unsigned)((h[i/4]>>(8*(i%4)))&255));
 out[32]=0;
}

static inline int officialFrame(char *out,size_t cap,const char *type,const char *payload){
 size_t n=strlen(payload);
 if(n>999)return -1;
 int w=snprintf(out,cap,"%s%3u%s",type,(unsigned)n,payload);
 return w<0||(size_t)w>=cap?-1:w;
}
static inline int officialKey(char *out,size_t cap,const char *key){
 return officialFrame(out,cap,"key",key);
}
static inline int officialChar(char *out,size_t cap,uint32_t cp){
 char p[32];
 if(cp==10||cp==13)return officialKey(out,cap,"RTN");
 if(cp==9)return officialKey(out,cap,"TAB");
 snprintf(p,sizeof p,"[ras]%u",(unsigned)(cp^53u));
 return officialKey(out,cap,p);
}
static inline bool parseDiscovery(const char *data,size_t len,char *name,size_t cap){
 if(len<6||data[0]!='B'||data[1]!='C')return false;
 char field[4]={data[2],data[3],data[4],0};
 int n=0,i=0;
 while(i<3&&field[i]==' ')i++;
 if(i==3)return false;
 for(;i<3;i++){
   if(field[i]<'0'||field[i]>'9')return false;
   n=n*10+field[i]-'0';
 }
 if(n<=0||(size_t)n>len-5||cap==0)return false;
 size_t j=0;
 for(i=0;i<n&&j+1<cap;i++){
   unsigned char c=(unsigned char)data[5+i];
   if(c<32||c==127)return false;
   if((c&0xc0)==0x80)continue;
   name[j++]=c<127?(char)c:'?';
 }
 name[j]=0;
 return j>0;
}
/* Returns 0 if incomplete, 1 if complete, -1 if incompatible. */
static inline int parseBanner(const char *data,size_t len,bool *password){
 if(len<6){
   if(len&&memcmp(data,"SIN",len<3?len:3))return -1;
   return 0;
 }
 if(memcmp(data,"SIN",3))return -1;
 char f[4]={data[3],data[4],data[5],0};
 int n=0,i=0;
 while(i<3&&f[i]==' ')i++;
 if(i==3)return -1;
 for(;i<3;i++){
   if(f[i]<'0'||f[i]>'9')return -1;
   n=n*10+f[i]-'0';
 }
 if(n<=0)return -1;
 if(len<(size_t)(6+n))return 0;
 char body[1000];
 memcpy(body,data+6,(size_t)n);body[n]=0;
 char os[32],a[32],b[32],version[32],extra;
 if(sscanf(body,"%31s %31s %31s %31s %c",os,a,b,version,&extra)!=4)return -1;
 if(!strcmp(a,"nop")&&!strcmp(b,"nop")){*password=false;return 1;}
 if(!strcmp(a,"pwd")&&!strcmp(b,"pwd")){*password=true;return 1;}
 return -1;
}
static inline void authToken(const char *passwordHash,char out[33]){
 char rev[33];
 for(int i=0;i<32;i++)rev[i]=passwordHash[31-i];
 rev[32]=0;md5hex(rev,out);
}
