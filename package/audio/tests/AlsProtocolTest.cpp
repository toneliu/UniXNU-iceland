// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include <random>
#define IOLog printf
#include "IcelandAls.h"
using Bytes=std::vector<uint8_t>;
static unsigned calls,readings,mlux;
extern "C" void iceland_als_sample(uint32_t ml){++readings;mlux=ml;}
static int send(void *, const uint8_t *p,uint32_t n){
    QcomQmiMessage m{};
    assert(n>=32 && !qcom_qmi_parse(p+32,n-32,&m) && m.type==0 && m.message==32);
    uint32_t len;
    auto *b=qcom_qmi_tlv(&m,1,&len);
    assert(b && len>34 && b[0]+2u==len && b[23]==2*calls && b[24]==2);
    if(!calls)assert(len==56 && !memcmp(b+39,"ambient_light",13));
    ++calls;
    return 0;
}
static void add(Bytes &b,unsigned key,Bytes m){
    b.push_back(key);b.push_back(m.size());b.insert(b.end(),m.begin(),m.end());
}
static Bytes message(bool lookup){
    Bytes id{9,1,0,0,0,0,0,0,0,17,2,0,0,0,0,0,0,0};
    Bytes m{13,0,0,0xc8,0x42,16,3};
    if(lookup){
        m.clear();
        add(m,10,{'a','m','b','i','e','n','t','_','l','i','g','h','t'});
        add(m,18,id);
        for(int i=0;i<18;i++)if(i!=0&&i!=9)id[i]=0xab;
    }
    Bytes evt{13,uint8_t(!lookup),uint8_t(lookup?3:4),0,0};
    add(evt,26,m);
    Bytes b;
    add(b,10,id);add(b,18,evt);
    Bytes packet(32);
    packet[0]=1;packet[4]=1;packet[8]=2;packet[12]=43;packet[24]=1;packet[28]=16;packet[29]=68;
    packet[20]=12+b.size();
    packet.insert(packet.end(),{4,0,0,33,0,uint8_t(b.size()+5),0,2,uint8_t(b.size()+2),0,uint8_t(b.size()),0});
    packet.insert(packet.end(),b.begin(),b.end());
    return packet;
}
int main(){
    QcomQrtr q{};
    qcom_qrtr_init(&q,1,send,nullptr);q.remote_node=2;
    IcelandAls a{};a.server=43;
    assert(a.request(q,true));
    auto p=message(true),r=message(false);
    a.receive(q,r.data(),r.size());assert(!readings);
    a.receive(q,p.data(),p.size());assert(a.lo==1&&a.hi==2&&calls==2);
    for(unsigned j=0;j<r.size();++j)a.receive(q,r.data(),j);
    for(auto i:{4,8,12,24,28,32,35,39,45}){
        auto tmp=r;tmp[i]^=64;a.receive(q,tmp.data(),tmp.size());
    }
    assert(!readings);a.receive(q,r.data(),r.size());
    assert(readings==1&&mlux==100000);
    uint32_t out=0;
    for(auto n:{0xbf800000u,0x7fc00000u,0x7f800000u,0x7f000000u})assert(!a.lux(n,out));
    std::mt19937 gen(123);
    for(int i=0;i<50000;++i){
        auto tmp=r;
        for(int j=0;j<6;j++)tmp[32+gen()%(tmp.size()-32)]=gen();
        a.receive(q,tmp.data(),tmp.size());
    }
    puts("PASS ALS lookup, subscription, sample, identity, truncations, invalid floats, 50000 mutations");
}
