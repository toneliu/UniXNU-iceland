// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only: compare the macOS display capability with the actual panel and ALS.
// Build: clang -fobjc-arc -framework Foundation -framework CoreGraphics -framework IOKit BrightnessProbe.m -o BrightnessProbe
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <IOKit/IOKitLib.h>
#import <dlfcn.h>
#import <sys/sysctl.h>

@protocol ReadBrightness
- (BOOL)isAlsSupported;
@end

static void readPanel(void) {
    for (NSString *name in @[@"AppleARMBacklight", @"AppleBacklightDisplay", @"AppleHIDALSService",
                             @"AppleUSBALSService", @"AppleALSColorSensor", @"AppleLMUController"]) {
        io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(name.UTF8String));
        printf("service.%s=%d\n", name.UTF8String, s != IO_OBJECT_NULL);
        if (!s) continue;
        if ([name isEqualToString:@"AppleARMBacklight"]) {
            NSDictionary *dict = CFBridgingRelease(IORegistryEntryCreateCFProperty(s, CFSTR("IODisplayParameters"), NULL, 0));
            NSDictionary *range = dict[@"brightness"];
            if (range) printf("panel.level=%d min=%d max=%d\n", [range[@"value"] intValue],
                              [range[@"min"] intValue], [range[@"max"] intValue]);
        }
        IOObjectRelease(s);
    }
    io_service_t als = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceNameMatching("als"));
    printf("registry.als=%d\n", als != IO_OBJECT_NULL);
    if (als) IOObjectRelease(als);
    io_iterator_t it;
    unsigned sensors = 0;
    if (!IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOHIDInterface"), &it)) {
        io_service_t s;
        while ((s = IOIteratorNext(it))) {
            NSNumber *page = CFBridgingRelease(IORegistryEntryCreateCFProperty(s, CFSTR("PrimaryUsagePage"), NULL, 0));
            NSNumber *usage = CFBridgingRelease(IORegistryEntryCreateCFProperty(s, CFSTR("PrimaryUsage"), NULL, 0));
            if (page.intValue == 0x20 && usage.intValue == 0x41) sensors++;
            IOObjectRelease(s);
        }
        IOObjectRelease(it);
        printf("hid.ambientLight=%u\n", sensors);
    }
}

int main(void) {
    @autoreleasepool {
        int vm = -1;
        size_t len = sizeof(vm);
        if (!sysctlbyname("kern.hv_vmm_present", &vm, &len, NULL, 0)) printf("vm=%d\n", vm);
        readPanel();
        void *ds = dlopen("/System/Library/PrivateFrameworks/DisplayServices.framework/DisplayServices", RTLD_LAZY | RTLD_LOCAL);
        void *cb = dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY | RTLD_LOCAL);
        if (!ds || !cb) return 2;
        int (*get)(CGDirectDisplayID, float *) = dlsym(ds, "DisplayServicesGetBrightness");
        bool (*can)(CGDirectDisplayID) = dlsym(ds, "DisplayServicesCanChangeBrightness");
        if (!get || !can) return 3;
        id<ReadBrightness, NSObject> client = [[NSClassFromString(@"BrightnessSystemClient") alloc] init];
        if ([client respondsToSelector:@selector(isAlsSupported)]) printf("core.alsSupported=%d\n", [client isAlsSupported]);
        CGDirectDisplayID list[16];
        uint32_t count = 0;
        if (CGGetOnlineDisplayList(16, list, &count)) return 4;
        for (unsigned i = 0; i < count; ++i) {
            CGDirectDisplayID d = list[i];
            if (!CGDisplayIsBuiltin(d)) continue;
            float b = -1;
            int result = get(d, &b);
            printf("builtin=%u canChange=%d getStatus=%d", d, can(d), result);
            if (result == 0) printf(" brightness=%.4f", b);
            puts("");
        }
    }
    return 0;
}
