# OPD2513 display brightness and ambient light

The existing KTZ8869 backlight driver publishes AppleARMBacklight. On an OPD2513 macOS 27.3 development build, CoreBrightness selected the virtual display path even though the panel and backlight are physical. The `iceland-panel.patch` limits the physical-panel compatibility adjustment to `corebrightnessd` with `backlight=1`; other callers retain the existing virtualization status.

The optional ALS path uses the existing ADSP GLINK / QRTR transport in the companion UniXNU-sheng checkout. With `adsp=3`, it discovers SSC QMI service 0x190 and requests the default `ambient_light` sensor. It publishes only real, validated milli-lux samples through an existing backlight IORegistry endpoint. A lost service or link invalidates the sample. The default ADSP mode keeps its existing behaviour.

The wire format was referenced from [the community Iceland sensor driver](https://github.com/mzakamin-hub/UniXNU-iceland/blob/b30c798/drivers/xnu/bsd/dev/hakios_iceland_sensors.c). The board implementation reuses UniXNU-sheng's QRTR and GLINK interfaces.

## Device checks

Build the two user-space tools on macOS in this directory:

```sh
clang -fobjc-arc -framework Foundation -framework CoreGraphics -framework IOKit BrightnessProbe.m -o /tmp/BrightnessProbe
clang -fobjc-arc -framework Foundation -framework CoreGraphics -framework IOKit PadSensors.m -o /tmp/PadSensors
/tmp/BrightnessProbe
/tmp/PadSensors
```

The probe reports the native brightness capability and ALS support. On the plus32 development build the built-in display reported `canChange=1`, `getStatus=0` and `core.alsSupported=1`, whereas the earlier plus31 build reported `canChange=0`, `getStatus=1000`, and `core.alsSupported=0`. Actual macOS light measurements remained unavailable (`kIOReturnNotReady`); the native ALS toggle and automatic brightness behaviour require further hardware validation.

`PadSensors` is read-only by default. The optional `--auto` mode runs in the logged-in session and uses DisplayServices only after fresh sensor samples arrive. It pauses during display sleep, after a manual adjustment, and when fresh data is missing. It is not installed or enabled automatically. Check the built-in display slider and actual panel brightness, then verify real readings in dark and bright conditions, including after reconnect and resume, before enabling `--auto`.

## Host regression tests

Run from the repository root with the sibling `UniXNU-sheng` checkout (tested at `4d9dcff`):

```sh
SHENG=../UniXNU-sheng/package
clang -g -O1 -fsanitize=address,undefined -I "$SHENG" -c "$SHENG/QcomQrtr.c" -o /tmp/iceland-qrtr.o
clang++ -std=c++17 -g -O1 -fsanitize=address,undefined -I "$SHENG" -I package/audio package/audio/tests/AlsProtocolTest.cpp /tmp/iceland-qrtr.o -o /tmp/iceland-als-test
/tmp/iceland-als-test
clang++ -std=c++17 -g -O1 -fsanitize=address,undefined -I "$SHENG" -I package/audio package/audio/tests/SscDiscoveryTest.cpp /tmp/iceland-qrtr.o -o /tmp/iceland-ssc-test
/tmp/iceland-ssc-test
```

The tests exercise synthetic QRTR discovery, service identity, subscription, malformed and truncated frames, invalid samples, and service loss. They do not prove that the device sensor is delivering samples.
