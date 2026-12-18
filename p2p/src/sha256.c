#include "sha256.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t ror(uint32_t x, unsigned n) { return (x >> n) | (x << (32-n)); }
static uint32_t ch(uint32_t x,uint32_t y,uint32_t z){return (x&y)^((~x)&z);} 
static uint32_t maj(uint32_t x,uint32_t y,uint32_t z){return (x&y)^(x&z)^(y&z);} 
static uint32_t b0(uint32_t x){return ror(x,2)^ror(x,13)^ror(x,22);} 
static uint32_t b1(uint32_t x){return ror(x,6)^ror(x,11)^ror(x,25);} 
static uint32_t s0(uint32_t x){return ror(x,7)^ror(x,18)^(x>>3);} 
static uint32_t s1(uint32_t x){return ror(x,17)^ror(x,19)^(x>>10);} 

void sha256(const unsigned char *data, size_t len, unsigned char digest[32]) {
    static const uint32_t k[64]={0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t bitlen=(uint64_t)len*8;
    size_t padded=((len+9+63)/64)*64;
    unsigned char *block=calloc(padded,1); if(!block) return;
    memcpy(block,data,len); block[len]=0x80;
    for(int i=0;i<8;i++) block[padded-1-i]=(unsigned char)(bitlen>>(i*8));
    for(size_t off=0;off<padded;off+=64){
        uint32_t w[64];
        for(int i=0;i<16;i++) w[i]=((uint32_t)block[off+i*4]<<24)|((uint32_t)block[off+i*4+1]<<16)|((uint32_t)block[off+i*4+2]<<8)|block[off+i*4+3];
        for(int i=16;i<64;i++) w[i]=w[i-16]+s0(w[i-15])+w[i-7]+s1(w[i-2]);
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for(int i=0;i<64;i++){uint32_t t1=hh+b1(e)+ch(e,f,g)+k[i]+w[i];uint32_t t2=b0(a)+maj(a,b,c);hh=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;}
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    free(block); for(int i=0;i<8;i++){digest[i*4]=(unsigned char)(h[i]>>24);digest[i*4+1]=(unsigned char)(h[i]>>16);digest[i*4+2]=(unsigned char)(h[i]>>8);digest[i*4+3]=(unsigned char)h[i];}
}
