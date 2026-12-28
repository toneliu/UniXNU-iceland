// SPDX-License-Identifier: BSD-2-Clause-Patent
// Opt-in user session helper. No service is installed at build time.
// Read hardware samples only. --auto adapts via DisplayServices when supported.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#import <dlfcn.h>
#import <unistd.h>

int main(int argc,char **argv){
  @autoreleasepool {
    BOOL automatic=NO;
    for(int i=1;i<argc;i++){
        if(!strcmp(argv[i],"--auto"))automatic=YES;
        else return 2;
    }
    io_service_t bl=IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching("AppleARMBacklight"));
    if(!bl)return 3;
    void *ds=dlopen("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices",RTLD_LAZY);
    int (*get)(CGDirectDisplayID,float *)=ds?dlsym(ds,"DisplayServicesGetBrightness"):NULL;
    int (*set)(CGDirectDisplayID,float)=ds?dlsym(ds,"DisplayServicesSetBrightness"):NULL;
    bool (*can)(CGDirectDisplayID)=ds?dlsym(ds,"DisplayServicesCanChangeBrightness"):NULL;
    uint64_t last=0;
    double fresh=0,pause=0,prior=0;
    float expected=-1,goal=-1;
    unsigned ticks=0;
    do {
      @autoreleasepool {
        CGDirectDisplayID d=CGMainDisplayID();
        double now=NSProcessInfo.processInfo.systemUptime;
        if(CGDisplayIsAsleep(d)||!CGDisplayIsBuiltin(d)||(prior&&now-prior>4)){
            prior=now;last=0;goal=expected=-1;pause=now+10;
        }else{
            prior=now;
            int rc=IORegistryEntrySetCFProperties(bl,(__bridge CFTypeRef)@{@"OPDReadALS":@1});
            NSNumber *v=rc?nil:CFBridgingRelease(IORegistryEntryCreateCFProperty(bl,CFSTR("OPDAmbientSample"),NULL,0));
            uint64_t x=v.unsignedLongLongValue;
            float cur=0;
            BOOL ok=get&&can&&set&&can(d)&&!get(d,&cur)&&cur>0&&cur<=1;
            if(ok&&expected>=0&&fabsf(cur-expected)>0.022f){pause=now+120;goal=-1;}
            if(!x){
                last=0;goal=expected=-1;fresh=0;
                if(!ticks)printf("ALS unavailable rc=%x\n",rc);
            }else if(x!=last){
                float lux=(uint32_t)x/1000.f;
                printf("ALS sample=%u lux=%.3f\n",(unsigned)(x>>32),lux);
                if(last && automatic && ok && now>=pause){
                    goal=fminf(.84f,.17f+.17f*log10f(1+lux));fresh=now;
                }
                last=x;
            }
            expected=ok?cur:-1;
            if(automatic && x && ok && now>=pause && goal>0 && now-fresh<=8 && fabsf(cur-goal)>.045f){
                float next=cur+fmaxf(-.03f,fminf(.03f,goal-cur));
                if(!set(d,next))expected=next;
                else goal=-1;
            }
        }
        fflush(stdout);++ticks;
      }
      if(automatic)sleep(1);
    }while(automatic);
    IOObjectRelease(bl);
  }
}
