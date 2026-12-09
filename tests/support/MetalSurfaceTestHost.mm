#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include "MetalSurfaceTestHost.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace
{

    std::atomic<std::uint32_t> g_probeOffMainAccesses{0};
    std::atomic<std::uint32_t> g_probeAccesses{0};
    std::atomic<bool> g_probePostNotificationOnWindow{false};

    void countProbeAccess()
    {
        g_probeAccesses.fetch_add(1, std::memory_order_relaxed);
        if (!NSThread.isMainThread)
        {
            g_probeOffMainAccesses.fetch_add(1, std::memory_order_relaxed);
        }
    }

} // namespace

@interface RxMetalTestProbeView : NSView
@end

@implementation RxMetalTestProbeView

- (BOOL)isHidden
{
    countProbeAccess();
    return [super isHidden];
}

- (NSWindow*)window
{
    countProbeAccess();
    if (g_probePostNotificationOnWindow.exchange(false, std::memory_order_acq_rel))
    {
        [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidChangeScreenNotification object:nil];
    }
    return [super window];
}

- (void)addObserver:(NSObject*)observer
         forKeyPath:(NSString*)keyPath
            options:(NSKeyValueObservingOptions)options
            context:(void*)context
{
    countProbeAccess();
    [super addObserver:observer forKeyPath:keyPath options:options context:context];
}

- (void)removeObserver:(NSObject*)observer forKeyPath:(NSString*)keyPath context:(void*)context
{
    countProbeAccess();
    [super removeObserver:observer forKeyPath:keyPath context:context];
}

- (void)removeObserver:(NSObject*)observer forKeyPath:(NSString*)keyPath
{
    countProbeAccess();
    [super removeObserver:observer forKeyPath:keyPath];
}

@end

namespace
{

    constexpr std::int64_t mainQueueStartTimeoutNanoseconds = 5 * static_cast<std::int64_t>(NSEC_PER_SEC);

    enum class MainQueueWork : std::uint8_t
    {
        pending,
        running,
        abandoned,
    };

    std::atomic<bool> gAppKitStartedOnMainThread{false};

    void ensureAppKit()
    {
        static dispatch_once_t s_once = 0;
        dispatch_once(&s_once, ^{
          [NSApplication sharedApplication];
          gAppKitStartedOnMainThread.store(NSThread.isMainThread, std::memory_order_release);
        });
    }

    bool runOnMain(void (^work)(void))
    {
        if (NSThread.isMainThread)
        {
            ensureAppKit();
            work();
            return true;
        }
        const auto state = std::make_shared<std::atomic<MainQueueWork>>(MainQueueWork::pending);
        dispatch_semaphore_t const finished = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{
          auto expected = MainQueueWork::pending;
          if (!state->compare_exchange_strong(expected, MainQueueWork::running, std::memory_order_acq_rel))
          {
              return;
          }
          ensureAppKit();
          work();
          static_cast<void>(dispatch_semaphore_signal(finished));
        });
        if (dispatch_semaphore_wait(finished, dispatch_time(DISPATCH_TIME_NOW, mainQueueStartTimeoutNanoseconds)) == 0)
        {
            return true;
        }
        auto expected = MainQueueWork::pending;
        if (state->compare_exchange_strong(expected, MainQueueWork::abandoned, std::memory_order_acq_rel))
        {
            static_cast<void>(
                std::fputs("MetalSurfaceTestHost: the main thread did not run its dispatch queue within 5 seconds, "
                           "so the AppKit call from a worker thread was skipped.\n",
                           stderr));
            return false;
        }
        static_cast<void>(dispatch_semaphore_wait(finished, DISPATCH_TIME_FOREVER));
        return true;
    }

    [[nodiscard]] CAMetalLayer* makeLayer(std::uint32_t width, std::uint32_t height)
    {
        CAMetalLayer* const layer = [CAMetalLayer layer];
        layer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        layer.framebufferOnly = YES;
        return layer;
    }

} // namespace

void* rxMetalTestCreateLayer(std::uint32_t width, std::uint32_t height)
{
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          retained = (__bridge_retained void*)makeLayer(width, height);
      }
    });
    return retained;
}

void* rxMetalTestCreateView(void* layer)
{
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
          NSView* const view = [[NSView alloc]
              initWithFrame:NSMakeRect(0, 0, metalLayer.drawableSize.width, metalLayer.drawableSize.height)];
          view.wantsLayer = YES;
          view.layer = metalLayer;
          retained = (__bridge_retained void*)view;
      }
    });
    return retained;
}

void* rxMetalTestCreateUnconfiguredLayer(std::uint32_t width, std::uint32_t height)
{
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const layer = [CAMetalLayer layer];
          layer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
          layer.device = nil;
          layer.pixelFormat = MTLPixelFormatRGBA16Float;
          layer.framebufferOnly = NO;
          retained = (__bridge_retained void*)layer;
      }
    });
    return retained;
}

RxMetalTestLayerState rxMetalTestQueryLayerState(void* layer)
{
    __block RxMetalTestLayerState state{};
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
          state.hasDevice = metalLayer.device != nil;
          state.bgra8Unorm = metalLayer.pixelFormat == MTLPixelFormatBGRA8Unorm;
          state.rgba16Float = metalLayer.pixelFormat == MTLPixelFormatRGBA16Float;
          state.framebufferOnly = metalLayer.framebufferOnly == YES;
          state.displaySyncEnabled = metalLayer.displaySyncEnabled == YES;
          state.maximumDrawableCount = static_cast<std::uint32_t>(metalLayer.maximumDrawableCount);
          if (metalLayer.name != nil)
          {
              state.name = metalLayer.name.UTF8String;
          }
      }
    });
    return state;
}

void* rxMetalTestCreateProbeView(void* layer)
{
    g_probeOffMainAccesses.store(0, std::memory_order_relaxed);
    g_probeAccesses.store(0, std::memory_order_relaxed);
    g_probePostNotificationOnWindow.store(false, std::memory_order_release);
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
          RxMetalTestProbeView* const view = [[RxMetalTestProbeView alloc]
              initWithFrame:NSMakeRect(0, 0, metalLayer.drawableSize.width, metalLayer.drawableSize.height)];
          view.wantsLayer = YES;
          view.layer = metalLayer;
          retained = (__bridge_retained void*)view;
      }
    });
    return retained;
}

std::uint32_t rxMetalTestProbeViewOffMainAccesses()
{
    return g_probeOffMainAccesses.load(std::memory_order_relaxed);
}

std::uint32_t rxMetalTestProbeViewAccesses()
{
    return g_probeAccesses.load(std::memory_order_relaxed);
}

void rxMetalTestArmProbeViewWindowNotification(bool armed)
{
    g_probePostNotificationOnWindow.store(armed, std::memory_order_release);
}

bool rxMetalTestDrainMainQueue()
{
    if (!NSThread.isMainThread)
    {
        return runOnMain(^{
        });
    }
    ensureAppKit();
    __block bool drained = false;
    dispatch_async(dispatch_get_main_queue(), ^{
      drained = true;
    });
    NSDate* const deadline = [NSDate dateWithTimeIntervalSinceNow:5.0];
    while (!drained && deadline.timeIntervalSinceNow > 0)
    {
        @autoreleasepool
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
        }
    }
    return drained;
}

void* rxMetalTestCreateLayerOnOtherDevice(void* nativeMetalDevice, std::uint32_t width, std::uint32_t height)
{
    if (nativeMetalDevice == nullptr)
    {
        return nullptr;
    }
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          id<MTLDevice> const bound = (__bridge id<MTLDevice>)nativeMetalDevice;
          for (id<MTLDevice> device in MTLCopyAllDevices())
          {
              if (device == bound)
              {
                  continue;
              }
              CAMetalLayer* const layer = makeLayer(width, height);
              layer.device = device;
              retained = (__bridge_retained void*)layer;
              return;
          }
      }
    });
    return retained;
}

void rxMetalTestSetDrawableSize(void* layer, std::uint32_t width, std::uint32_t height)
{
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
          metalLayer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
      }
    });
}

void rxMetalTestSetContentsScale(void* layer, double scale)
{
    runOnMain(^{
      @autoreleasepool
      {
          CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
          metalLayer.contentsScale = static_cast<CGFloat>(scale);
      }
    });
}

void rxMetalTestSetViewHidden(void* view, bool hidden)
{
    runOnMain(^{
      @autoreleasepool
      {
          NSView* const nsView = (__bridge NSView*)view;
          nsView.hidden = hidden ? YES : NO;
      }
    });
}

std::uint32_t rxMetalTestScreenCount()
{
    __block std::uint32_t count = 0;
    runOnMain(^{
      @autoreleasepool
      {
          count = static_cast<std::uint32_t>(NSScreen.screens.count);
      }
    });
    return count;
}

std::uint32_t rxMetalTestDisplayRefreshHz()
{
    __block std::uint32_t hz = 0;
    runOnMain(^{
      @autoreleasepool
      {
          hz = static_cast<std::uint32_t>(NSScreen.mainScreen.maximumFramesPerSecond);
      }
    });
    return hz;
}

void rxMetalTestRelease(void* object)
{
    if (object == nullptr)
    {
        return;
    }
    runOnMain(^{
      CFRelease(object);
    });
}

void* rxMetalTestCreateNonLayerObject()
{
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          retained = (__bridge_retained void*)[[NSObject alloc] init];
      }
    });
    return retained;
}

bool rxMetalTestSupportsGpuTraceDocument()
{
    __block bool supported = false;
    runOnMain(^{
      @autoreleasepool
      {
          MTLCaptureManager* const manager = [MTLCaptureManager sharedCaptureManager];
          supported = manager != nil && [manager supportsDestination:MTLCaptureDestinationGPUTraceDocument];
      }
    });
    return supported;
}

bool rxMetalTestAppKitStartedOnMainThread()
{
    return gAppKitStartedOnMainThread.load(std::memory_order_acquire);
}

void rxMetalTestPumpMainRunLoop(double seconds)
{
    if (!NSThread.isMainThread)
    {
        return;
    }
    static_cast<void>(CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, true));
}

namespace
{

    [[nodiscard]] void* createMetalTestWindow(
        void* layer, double x, double y, double width, double height, void** view, bool orderFront)
    {
        __block void* retainedWindow = nullptr;
        __block void* retainedView = nullptr;
        runOnMain(^{
          @autoreleasepool
          {
              CAMetalLayer* const metalLayer = (__bridge CAMetalLayer*)layer;
              NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(x, y, width, height)
                                                                   styleMask:NSWindowStyleMaskBorderless
                                                                     backing:NSBackingStoreBuffered
                                                                       defer:NO];
              window.releasedWhenClosed = NO;
              window.opaque = YES;
              NSView* const content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
              content.wantsLayer = YES;
              content.layer = metalLayer;
              window.contentView = content;
              if (NSApp.activationPolicy == NSApplicationActivationPolicyProhibited)
              {
                  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
              }
              [NSApp activate];
              if (orderFront)
              {
                  [window orderFrontRegardless];
              }
              retainedWindow = (__bridge_retained void*)window;
              retainedView = (__bridge_retained void*)content;
          }
        });
        if (view != nullptr)
        {
            *view = retainedView;
        }
        else
        {
            rxMetalTestRelease(retainedView);
        }
        return retainedWindow;
    }

} // namespace

void* rxMetalTestCreateWindow(void* layer, double x, double y, double width, double height, void** view)
{
    return createMetalTestWindow(layer, x, y, width, height, view, true);
}

void* rxMetalTestCreateUnorderedWindow(void* layer, double x, double y, double width, double height, void** view)
{
    return createMetalTestWindow(layer, x, y, width, height, view, false);
}

void rxMetalTestOrderWindowFront(void* window)
{
    runOnMain(^{
      @autoreleasepool
      {
          [(__bridge NSWindow*)window orderFrontRegardless];
      }
    });
}

void* rxMetalTestCreateCoverWindow(double x, double y, double width, double height)
{
    __block void* retained = nullptr;
    runOnMain(^{
      @autoreleasepool
      {
          NSWindow* const window = [[NSWindow alloc] initWithContentRect:NSMakeRect(x, y, width, height)
                                                               styleMask:NSWindowStyleMaskBorderless
                                                                 backing:NSBackingStoreBuffered
                                                                   defer:NO];
          window.releasedWhenClosed = NO;
          window.opaque = YES;
          window.backgroundColor = NSColor.blackColor;
          window.level = NSFloatingWindowLevel;
          [window orderFrontRegardless];
          retained = (__bridge_retained void*)window;
      }
    });
    return retained;
}

void rxMetalTestOrderWindowOut(void* window)
{
    runOnMain(^{
      @autoreleasepool
      {
          [(__bridge NSWindow*)window orderOut:nil];
      }
    });
}

bool rxMetalTestWindowOccluded(void* window)
{
    __block bool occluded = true;
    runOnMain(^{
      @autoreleasepool
      {
          NSWindow* const nsWindow = (__bridge NSWindow*)window;
          occluded = (nsWindow.occlusionState & NSWindowOcclusionStateVisible) == 0;
      }
    });
    return occluded;
}

bool rxMetalTestWaitForWindowOcclusion(void* window, bool occluded, double seconds)
{
    if (!NSThread.isMainThread)
    {
        return false;
    }
    NSDate* const deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (rxMetalTestWindowOccluded(window) != occluded)
    {
        if (deadline.timeIntervalSinceNow <= 0)
        {
            return false;
        }
        @autoreleasepool
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
        }
    }
    return true;
}

void rxMetalTestPostWindowOcclusionChange()
{
    runOnMain(^{
      @autoreleasepool
      {
          [[NSNotificationCenter defaultCenter] postNotificationName:NSWindowDidChangeOcclusionStateNotification
                                                              object:nil];
      }
    });
}

namespace
{

    void postWindowNotification(NSNotificationName name)
    {
        runOnMain(^{
          @autoreleasepool
          {
              [[NSNotificationCenter defaultCenter] postNotificationName:name object:nil];
          }
        });
    }

} // namespace

void rxMetalTestPostWindowMiniaturize()
{
    postWindowNotification(NSWindowDidMiniaturizeNotification);
}

void rxMetalTestPostWindowDeminiaturize()
{
    postWindowNotification(NSWindowDidDeminiaturizeNotification);
}

bool rxMetalTestSetWindowMiniaturized(void* window, bool miniaturized, double seconds)
{
    if (!NSThread.isMainThread)
    {
        return false;
    }
    NSWindow* const nsWindow = (__bridge NSWindow*)window;
    NSNotificationName const name =
        miniaturized ? NSWindowDidMiniaturizeNotification : NSWindowDidDeminiaturizeNotification;
    __block bool notified = false;
    id const token = [[NSNotificationCenter defaultCenter] addObserverForName:name
                                                                       object:nsWindow
                                                                        queue:nil
                                                                   usingBlock:^(NSNotification*) {
                                                                     notified = true;
                                                                   }];
    nsWindow.styleMask = nsWindow.styleMask | NSWindowStyleMaskTitled | NSWindowStyleMaskMiniaturizable;
    if (miniaturized)
    {
        [nsWindow miniaturize:nil];
    }
    else
    {
        [nsWindow deminiaturize:nil];
    }
    NSDate* const deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (!notified && deadline.timeIntervalSinceNow > 0)
    {
        @autoreleasepool
        {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.005, true);
        }
    }
    [[NSNotificationCenter defaultCenter] removeObserver:token];
    return notified && nsWindow.miniaturized == miniaturized;
}

bool rxMetalTestWindowNotificationNamesMatch()
{
    return
        [NSWindowDidChangeOcclusionStateNotification isEqualToString:@"NSWindowDidChangeOcclusionStateNotification"] &&
        [NSWindowDidMiniaturizeNotification isEqualToString:@"NSWindowDidMiniaturizeNotification"] &&
        [NSWindowDidDeminiaturizeNotification isEqualToString:@"NSWindowDidDeminiaturizeNotification"] &&
        [NSWindowDidChangeScreenNotification isEqualToString:@"NSWindowDidChangeScreenNotification"] &&
        [NSWindowWillCloseNotification isEqualToString:@"NSWindowWillCloseNotification"] &&
        [NSApplicationDidChangeScreenParametersNotification
            isEqualToString:@"NSApplicationDidChangeScreenParametersNotification"];
}
