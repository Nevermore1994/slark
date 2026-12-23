# Slark

![License](https://img.shields.io/badge/license-MIT-blue.svg)
![Platform](https://img.shields.io/badge/platform-iOS%20%7C%20Android-lightgrey.svg)
![Version](https://img.shields.io/badge/version-0.0.1-green.svg)
![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)

[![CI](https://github.com/Nevermore1994/slark/actions/workflows/cmake.yml/badge.svg?branch=main)](https://github.com/Nevermore1994/slark/actions/workflows/cmake.yml)

- [中文文档](README_zh.md)

Slark is a video player for iOS and Android written in C++23. Demuxing, A/V sync and playback control live in the library; decoding is done by the platform (VideoToolbox on iOS, MediaCodec on Android). The only third-party dependency is OpenSSL, and only for HTTPS.

## Features

- Sources: local files, HTTP/HTTPS progressive MP4, HLS (`.m3u8` VOD, TS segments, master playlists with variants)
- Containers: MP4/MOV (H.264 + AAC), WAV (PCM), MPEG-TS inside HLS
- Decoding: system hardware decoders for H.264 and AAC (VideoToolbox / AudioToolbox on iOS, MediaCodec on Android); WAV PCM needs no decoding
- Playback: prepare / play / pause, stop (iOS) and release; accurate and fast seek; volume and mute; loop; playback time range; Android gets a foreground/background switch
- A/V sync: system clock based, drops late frames up to a cap per vsync
- Rendering: Metal or OpenGL ES on iOS, switchable while playing; OpenGL ES on Android via SurfaceView or TextureView; rotation on both, render size on Android
- State and events: PlayerState and progress callbacks, plus FirstFrameRendered / SeekDone / PlayEnd / UpdateCacheTime / OnError
- Extras: log configuration, debug snapshot, perf reporting
- Build switches: `-DENABLE_HTTPS=OFF` drops HTTPS, `-DDISABLE_HTTP=ON` drops the whole HTTP module

## Supported platforms

### iOS
- iOS 16.5+
- arm64 on device, arm64 / x86_64 on the simulator
- CocoaPods

### Android
- API 29 (Android 10)+
- arm64-v8a by default; add `-PslarkEmulatorAbi=x86_64` to build x86_64 for emulator tests
- Gradle / CMake

## HTTPS and OpenSSL

HTTPS runs on OpenSSL 3.0.13. On iOS and Android it is cross-compiled from source, with the tarball cached in `.cache/openssl/` and the build output in `build*/deps/openssl/`. Host builds skip it and use the system OpenSSL via `find_package(OpenSSL)`.

```bash
# drop HTTPS, keep HTTP
cmake -B build -DENABLE_HTTPS=OFF

# drop the whole HTTP module
cmake -B build -DDISABLE_HTTP=ON
# or
./build.sh --disable_http
```

## Installation

### iOS

The podspec lives at the repo root. Point your `Podfile` at it (the demo does the same):

```ruby
pod 'slark', :path => '/path/to/slark'
```

Then `pod install`.

### Android

There is no published Maven artifact. Either include `src/platform/Android/sdk` as a Gradle module, as the demo does with `implementation(project(":sdk"))`, or build the AAR:

```bash
./build.sh -p Android -t Release --aar
```

## Quick start

### iOS

```objc
#import <SlarkPlayer.h>

SlarkPlayer *player = [[SlarkPlayer alloc] init:@"path/to/video.mp4"];
player.delegate = self;

SlarkViewController *playerController =
    [[SlarkViewController alloc] initWithPlayer:self.view.bounds player:player];
[self addChildViewController:playerController];
[self.view addSubview:playerController.view];

[player prepare];
[player play];
[player pause];
[player stop];

[player seek:30.0];
[player setVolume:0.8];
[player setLoop:YES];

// ISlarkPlayerObserver
- (void)notifyTime:(NSString *)playerId time:(double)time {
}

- (void)notifyState:(NSString *)playerId state:(SlarkPlayerState)state {
}

- (void)notifyEvent:(NSString *)playerId event:(SlarkPlayerEvent)event value:(NSString *)value {
}
```

### Android

```kotlin
import com.slark.api.*

// once, in Application
SlarkSdk.init(application)

val config = SlarkPlayerConfig("path/to/video.mp4")
val player = SlarkPlayerFactory.createPlayer(config)

// SurfaceView and TextureView are both accepted
player?.setRenderTarget(SlarkRenderTarget.FromTextureView(textureView))

player?.setObserver(object : SlarkPlayerObserver {
    override fun notifyTime(playerId: String, time: Double) {
    }

    override fun notifyState(playerId: String, state: SlarkPlayerState) {
    }

    override fun notifyEvent(playerId: String, event: SlarkPlayerEvent, value: String) {
    }
})

player?.prepare()
player?.play()
player?.pause()
player?.seekTo(30.0, true)   // seekTo(time, accurate)
player?.volume = 0.8f
player?.isLoop = true
player?.release()
```

## Development

Requirements:
- macOS with Xcode 16+ for iOS builds; the full host test suite needs a libc++ with `std::jthread` (Xcode 26)
- CMake 3.20+
- a C++23 compiler
- Android builds: SDK 35, NDK 27.0.12077973, CMake 3.22.1

```bash
git clone https://github.com/Nevermore1994/slark.git
cd slark

./build.sh                                 # host build (base + http) and run tests
./build.sh --with_core                     # host build including core
./build.sh -p iOS -t Release               # generate the iOS Xcode project
./build.sh -p iOS -t Release --framework   # build the device + simulator XCFramework
./build.sh -p Android -t Release           # generate the Android project
./build.sh -p Android -t Release --aar     # build the AAR
```

Tests:

```bash
# host unit tests
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# simulator integration tests (iOS defaults to iPhone 17 Pro; Android needs an online emulator)
./scripts/run_integration_test.sh ios
./scripts/run_integration_test.sh android
```

CI (`.github/workflows/cmake.yml`) builds the iOS device and simulator targets, runs the simulator integration tests and the host unit tests on the same macOS runner, builds Android arm64-v8a, and runs the Android instrumentation tests on an x86_64 emulator.

## Demo projects

- `demo/iOS/demo/`: iOS demo, audio and video playback
- `demo/Android/`: Android demo, local and network playback

```bash
./build.sh -p iOS --demo
./build.sh -p Android --demo
```

## API documentation

- [iOS API](docs/ios-api.md)
- [Android API](docs/android-api.md)
- [Coroutines](docs/coroutine.md)

## Roadmap

- [ ] Startup time
- [ ] Performance
- [ ] Support FLV and DASH
- [ ] Support H.265 and AV1
- [ ] HDR
- [ ] Variable playback speed (0.5x - 2.0x)
- [ ] Live streams
- [ ] HLS fMP4
- [ ] HLS `EXT-X-MAP` init segments
- [ ] HLS `EXT-X-DISCONTINUITY` timeline and decoder switching

## License

MIT, see [LICENSE](LICENSE).

## Author

Nevermore - [875229565@qq.com](mailto:875229565@qq.com)
