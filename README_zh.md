# Slark

![License](https://img.shields.io/badge/license-MIT-blue.svg)
![Platform](https://img.shields.io/badge/platform-iOS%20%7C%20Android-lightgrey.svg)
![Version](https://img.shields.io/badge/version-0.0.1-green.svg)
![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)

[![CI](https://github.com/Nevermore1994/slark/actions/workflows/cmake.yml/badge.svg?branch=main)](https://github.com/Nevermore1994/slark/actions/workflows/cmake.yml)

- [English Documentation](README.md)

Slark 是一个用 C++23 写的视频播放器，目前跑在 iOS 和 Android 上。解封装、音画同步、播放控制都在这个库里，解码交给系统（iOS 用 VideoToolbox，Android 用 MediaCodec）。第三方依赖只有一个 OpenSSL，而且只在用 HTTPS 时才需要。

## 功能

- 播放源：本地文件、HTTP/HTTPS 渐进式播放（MP4）、HLS（`.m3u8`，VOD，TS 分片，master playlist 多码率可选）
- 封装格式：MP4/MOV（H.264 + AAC）、WAV（PCM）、HLS 里的 MPEG-TS
- 解码：走系统硬解，视频 H.264、音频 AAC（iOS 用 VideoToolbox / AudioToolbox，Android 用 MediaCodec），WAV 的 PCM 不用解码
- 播放控制：prepare / play / pause，stop（iOS）和 release；精确和快速 seek；音量与静音；循环；播放时间区间（timeRange）；Android 侧有前后台切换回调
- 音画同步：按系统时钟同步，落后时每个 vsync 最多丢若干帧追进度
- 渲染：iOS 用 Metal 或 OpenGL ES，可在播放中切换；Android 用 OpenGL ES 输出到 SurfaceView / TextureView；两端都支持旋转，Android 还能设置渲染尺寸
- 状态与事件：PlayerState 和进度回调；事件 FirstFrameRendered / SeekDone / PlayEnd / UpdateCacheTime / OnError
- 其他：日志配置、调试快照、性能上报
- 构建开关：`-DENABLE_HTTPS=OFF` 只关 HTTPS，`-DDISABLE_HTTP=ON` 关掉整个 HTTP 模块

## 支持平台

### iOS
- 最低版本：iOS 16.5
- 架构：真机 arm64；模拟器 arm64 / x86_64
- 集成方式：CocoaPods

### Android
- 最低版本：API 29（Android 10）
- 架构：默认 arm64-v8a；跑模拟器测试时可以用 `-PslarkEmulatorAbi=x86_64` 编 x86_64
- 集成方式：Gradle / CMake

## HTTPS 与 OpenSSL

HTTPS 用的是 OpenSSL 3.0.13。iOS 和 Android 都从源码交叉编译，源码缓存在 `.cache/openssl/`，产物在 `build*/deps/openssl/`。桌面（host）构建不编它，直接 `find_package(OpenSSL)` 用系统的库。

不需要 HTTPS 时可以关掉：

```bash
# 只关 HTTPS，HTTP 还在
cmake -B build -DENABLE_HTTPS=OFF

# 整个 HTTP 模块都不要
cmake -B build -DDISABLE_HTTP=ON
# 或者
./build.sh --disable_http
```

## 安装

### iOS

podspec 在仓库根目录，Podfile 直接指过去（示例工程就是这么用的）：

```ruby
pod 'slark', :path => '/path/to/slark'
```

然后 `pod install`。

### Android

没有发布 Maven 产物。可以把 `src/platform/Android/sdk` 当一个 Gradle 模块引入（示例工程用的 `implementation(project(":sdk"))`），或者自己编 AAR：

```bash
./build.sh -p Android -t Release --aar
```

## 快速开始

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

// 初始化一次，放在 Application 里
SlarkSdk.init(application)

val config = SlarkPlayerConfig("path/to/video.mp4")
val player = SlarkPlayerFactory.createPlayer(config)

// SurfaceView 和 TextureView 都可以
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
player?.seekTo(30.0, true)   // seekTo(秒, 是否精确)
player?.volume = 0.8f
player?.isLoop = true
player?.release()
```

## 开发

环境要求：
- macOS + Xcode 16 以上（只有编 iOS 才需要）；跑完整 host 单测需要带 `std::jthread` 的 libc++（Xcode 26）
- CMake 3.20+
- 支持 C++23 的编译器
- Android 构建：SDK 35、NDK 27.0.12077973、CMake 3.22.1

```bash
git clone https://github.com/Nevermore1994/slark.git
cd slark

./build.sh                                 # host 构建（base + http）并跑测试
./build.sh --with_core                     # host 构建包含 core
./build.sh -p iOS -t Release               # 生成 iOS Xcode 工程
./build.sh -p iOS -t Release --framework   # 编真机 + 模拟器的 XCFramework
./build.sh -p Android -t Release           # 生成 Android 工程
./build.sh -p Android -t Release --aar     # 编 AAR
```

测试：

```bash
# host 单测
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# 模拟器集成测试（iOS 默认用 iPhone 17 Pro；Android 需要先起一个在线模拟器）
./scripts/run_integration_test.sh ios
./scripts/run_integration_test.sh android
```

CI（`.github/workflows/cmake.yml`）会编 iOS 真机和模拟器两个目标，在同一个 macOS runner 上接着跑模拟器集成测试和 host 单测；Android 编 arm64-v8a，并在 x86_64 模拟器上跑 instrumentation 测试。

## 示例项目

- `demo/iOS/demo/`：iOS 示例，音视频播放
- `demo/Android/`：Android 示例，本地和网络播放

```bash
./build.sh -p iOS --demo
./build.sh -p Android --demo
```

## API 文档

- [iOS API](docs/ios-api.md)
- [Android API](docs/android-api.md)
- [协程](docs/coroutine.md)

## 路线图

- [ ] 启动耗时
- [ ] 性能
- [ ] 支持 FLV 和 DASH
- [ ] 支持 H265 和 AV1
- [ ] HDR
- [ ] 变速播放（0.5x - 2.0x）
- [ ] 直播流
- [ ] HLS fMP4
- [ ] HLS `EXT-X-MAP` 初始化片段
- [ ] HLS `EXT-X-DISCONTINUITY` 时间轴与解码器切换

## 许可证

MIT，见 [LICENSE](LICENSE)。

## 作者

Nevermore - [875229565@qq.com](mailto:875229565@qq.com)
