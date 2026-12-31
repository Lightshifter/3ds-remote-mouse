#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define RM_PORT 49335
#define RM_HEADER 20
#define RM_MAX_TEXT 512
enum { P_MOVE=1, P_STATE, P_CLICK, P_KEY, P_TEXT, P_HEARTBEAT, P_BYE };

static inline void put16(uint8_t *p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static inline void put32(uint8_t *p,uint32_t v){
    for(int i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));
}
static inline uint32_t get32(const uint8_t *p){
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline int makePacket(uint8_t *out,int type,uint32_t session,uint32_t seq,
                             uint32_t instance,const void *payload,size_t len){
    memcpy(out,"3DRM",4);
    out[4]=1;out[5]=(uint8_t)type;put16(out+6,(uint16_t)len);
    put32(out+8,session);put32(out+12,seq);put32(out+16,instance);
    if(len)memcpy(out+RM_HEADER,payload,len);
    return RM_HEADER+(int)len;
}
