// SPDX-License-Identifier: BSD-2-Clause-Patent
// QMI SSC v1 on OPD2513. Only request the default ambient_light sensor.
// Wire format reference: hakios_iceland_sensors.c, mzakamin-hub/UniXNU-iceland.
#pragma once
#include "QcomQrtr.h"
#include <string.h>
extern "C" void iceland_als_sample(uint32_t milliLux);
extern "C" void iceland_als_invalidate(void);
struct IcelandAls {
    static constexpr uint64_t lookup=0xababababababababULL;
    static constexpr uint32_t port=0x4410;
    uint64_t lo,hi;
    uint32_t server;
    uint16_t tx;
    unsigned samples;
    static uint32_t word(const uint8_t *p) {
        return p[0]|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);
    }
    // Bounded, nonrecursive protobuf reader. Reject incomplete or overflowing fields.
    struct Slice {
        const uint8_t *p;
        unsigned n;
        bool var(uint64_t &v) {
            v=0;
            for(unsigned i=0;i<10 && n;i++) {
                uint8_t c=*p++; --n;
                if(i==9 && c>1) return false;
                v|=uint64_t(c&127)<<(7*i);
                if(!(c&128)) return true;
            }
            return false;
        }
        bool field(unsigned &key,uint64_t &v,Slice &body) {
            uint64_t k=0,size=0;
            if(!var(k)||k<8||k>0xffffffffu) return false;
            key=unsigned(k); v=0; body={};
            switch(key&7u) {
                case 0:return var(v);
                case 1:size=8;break;
                case 5:size=4;break;
                case 2:if(!var(size))return false;break;
                default:return false;
            }
            if(size>n)return false;
            body={p,unsigned(size)};
            if((key&7u)!=2)for(unsigned i=0;i<size;i++)v|=uint64_t(p[i])<<(8*i);
            n-=unsigned(size);p+=size;return true;
        }
        bool get(unsigned wanted,uint64_t &value,Slice &body) const {
            Slice r=*this;
            bool found=false;
            while(r.n) {
                unsigned k;uint64_t v;Slice b;
                if(!r.field(k,v,b))return false;
                if(k==wanted && !found){value=v;body=b;found=true;}
            }
            return found;
        }
    };
    static bool lux(uint32_t bits,uint32_t &m) {
        unsigned e=(bits>>23)&255u;
        if((bits>>31)||e>144)return false;
        uint64_t value=uint64_t(0x800000u|(bits&0x7fffffu))*1000;
        m=e<97?0u:uint32_t(value>>(150-e));
        return m<=200000000u;
    }
    bool request(QcomQrtr &q,bool find) {
        uint8_t buf[96]={0,0,0,0x20,0,0,0,1,0,0,0,0};
        uint8_t *p=buf+12;
        *p++=10;*p++=18;*p++=9;
        uint64_t a=find?lookup:lo,b=find?lookup:hi;
        memcpy(p,&a,8);p+=8;*p++=17;memcpy(p,&b,8);p+=8;
        const uint8_t config[]={21,uint8_t(find?0:2),2,0,0,26,4,8,1,16,0,34};
        memcpy(p,config,sizeof config);p+=sizeof config;
        if(find) {
            const uint8_t msg[]={21,18,19,10,13,'a','m','b','i','e','n','t','_','l','i','g','h','t',16,0,24,1};
            memcpy(p,msg,sizeof msg);p+=sizeof msg;
        } else *p++=0;
        buf[10]=uint8_t(p-buf-12);buf[8]=buf[10]+2;
        *p++=16;*p++=1;*p++=0;*p++=1;
        buf[5]=uint8_t(p-buf-7);++tx;buf[1]=uint8_t(tx);buf[2]=uint8_t(tx>>8);
        return !qcom_qrtr_send_data(&q,port,q.remote_node,server,buf,uint32_t(p-buf));
    }
    void receive(QcomQrtr &q,const uint8_t *packet,unsigned n) {
        if(n<32 || word(packet+4)!=QCOM_QRTR_DATA || word(packet+8)!=q.remote_node ||
           word(packet+12)!=server || word(packet+24)!=q.local_node || word(packet+28)!=port ||
           word(packet+20)>n-32)return;
        QcomQmiMessage msg{};
        if(qcom_qmi_parse(packet+32,word(packet+20),&msg)||msg.type!=4||
           (msg.message!=0x21 && msg.message!=0x22))return;
        uint32_t len=0;
        const uint8_t *b=qcom_qmi_tlv(&msg,2,&len);
        if(!b||len<2||unsigned(b[0]+256*b[1])!=len-2)return;
        Slice data{b+2,len-2},id{},evt{},m{},tmp{};
        uint64_t a=0,h=0,u=0,mid=0;
        if(!data.get(10,u,id)||!id.get(9,a,tmp)||!id.get(17,h,tmp))return;
        while(data.n) {
            unsigned k;
            if(!data.field(k,u,evt))return;
            if(k!=18 || (!evt.get(13,mid,tmp)&&!evt.get(8,mid,tmp)) || !evt.get(26,u,m))continue;
            if(a==lookup && h==lookup && mid==768 && !(lo|hi)) {
                Slice name{},uid{};uint64_t l=0,r=0;
                if(!m.get(10,u,name)||name.n!=13||memcmp(name.p,"ambient_light",13)||
                   !m.get(18,u,uid)||!uid.get(9,l,tmp)||!uid.get(17,r,tmp)||!(l|r))continue;
                lo=l;hi=r;
                bool ok=request(q,false);
                IOLog("iceland-als: on-change queued=%u\n",unsigned(ok));
                if(!ok)lo=hi=0;
            } else if((lo|hi) && a==lo && h==hi && mid==1025) {
                uint64_t bits=0;
                if(!m.get(13,bits,tmp)) {
                    if(!m.get(10,u,tmp)||tmp.n<4||tmp.n%4)continue;
                    bits=word(tmp.p);
                }
                uint32_t ml=0;
                if(lux(uint32_t(bits),ml)) {
                    if(!samples++)IOLog("iceland-als: first measurement received\n");
                    iceland_als_sample(ml);
                }
            }
        }
    }
};
