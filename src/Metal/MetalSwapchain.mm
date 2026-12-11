#include "Internal/MetalFactory.h"
#include "Metal/MetalInternal.h"

#include "Internal/SwapchainViewFormats.h"

@interface RachisMetalWindowObserver : NSObject
- (instancetype)initWithVisibility:(std::weak_ptr<rachis::metal::MetalViewVisibility>)visibility;
- (void)windowStateChanged:(NSNotification*)notification;
@end

namespace rachis::metal
{

    namespace
    {

        constexpr NSUInteger nsWindowOcclusionStateVisible = 1U << 1U;

        constexpr auto metalVisibilityBackstop = std::chrono::milliseconds(250);

        constexpr auto metalHiddenRefreshInterval = std::chrono::milliseconds(4);

        constexpr auto metalRestoredOcclusionGrace = std::chrono::milliseconds(500);

        [[nodiscard]] constexpr std::uint64_t metalDurationNs(std::chrono::nanoseconds duration) noexcept
        {
            return static_cast<std::uint64_t>(duration.count());
        }

        [[nodiscard]] constexpr bool metalElapsedAtLeast(std::uint64_t nowNs,
                                                         std::uint64_t sinceNs,
                                                         std::chrono::nanoseconds duration) noexcept
        {
            return nowNs >= sinceNs && nowNs - sinceNs >= metalDurationNs(duration);
        }

        [[nodiscard]] std::uint64_t metalNowNs() noexcept
        {
            return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                  std::chrono::steady_clock::now().time_since_epoch())
                                                  .count());
        }

        void postMetalMainQueue(dispatch_block_t block) noexcept
        {
#ifdef RACHIS_TESTING
            test::viewVisibilityMainQueuePosts().fetch_add(1, std::memory_order_relaxed);
#endif
            dispatch_async(dispatch_get_main_queue(), block);
        }

        void discardMetalDrawableFetch(std::shared_ptr<MetalDrawableFetch>& fetch) noexcept
        {
            if (fetch == nullptr)
            {
                return;
            }
            bool discarded = false;
            @autoreleasepool
            {
                id<CAMetalDrawable> drawable = nil;
                {
                    std::scoped_lock const fetchLock(fetch->mutex);
                    fetch->orphaned = true;
                    drawable = fetch->drawable;
                    fetch->drawable = nil;
                }
                discarded = drawable != nil;
                drawable = nil;
            }
#ifdef RACHIS_TESTING
            if (discarded)
            {
                test::discardedOrphanDrawables().fetch_add(1, std::memory_order_relaxed);
            }
#else
            static_cast<void>(discarded);
#endif
            fetch = nullptr;
        }

        enum class MetalWindowEvent : std::uint8_t
        {
            refresh,
            deminiaturized,
            occlusionChanged,
        };

        struct MetalWindowState final
        {
            bool orderedOut = false;
            bool miniaturized = false;
            bool occluded = false;
        };

        [[nodiscard]] MetalWindowState readMetalWindowState(id window) noexcept
        {
            MetalWindowState state;
#ifdef RACHIS_TESTING
            state.miniaturized = test::injectedWindowMiniaturized().load(std::memory_order_acquire);
            state.occluded = test::injectedWindowOccluded().load(std::memory_order_acquire);
#endif
            if (window == nil)
            {
                return state;
            }
            const id visible = [window valueForKey:@"visible"];
            state.orderedOut = visible != nil && ![visible boolValue];
            state.miniaturized = state.miniaturized || [[window valueForKey:@"miniaturized"] boolValue];
            const id occlusion = [window valueForKey:@"occlusionState"];
            state.occluded =
                state.occluded ||
                (occlusion != nil && ([occlusion unsignedIntegerValue] & nsWindowOcclusionStateVisible) == 0);
            return state;
        }

        [[nodiscard]] std::uint64_t metalIntervalNs(NSTimeInterval seconds) noexcept
        {
            return seconds > 0.0 && seconds < 10.0 ? static_cast<std::uint64_t>(std::llround(seconds * 1.0e9)) : 0;
        }

        struct MetalScreenIntervals final
        {
            std::uint64_t minRefreshIntervalNs = 0;
            std::uint64_t maxRefreshIntervalNs = 0;
        };

        [[nodiscard]] MetalScreenIntervals readMetalScreenIntervals(id window) noexcept
        {
            id const screen = window != nil ? [window valueForKey:@"screen"] : nil;
            if (screen == nil)
            {
                return {};
            }
            const auto interval = [&](NSString* key) -> std::uint64_t {
                return metalIntervalNs([[screen valueForKey:key] doubleValue]);
            };
            return MetalScreenIntervals{
                .minRefreshIntervalNs = interval(@"minimumRefreshInterval"),
                .maxRefreshIntervalNs = interval(@"maximumRefreshInterval"),
            };
        }

        [[nodiscard]] MetalWindowEvent classifyMetalWindowNotification(NSNotification* notification, id window) noexcept
        {
            if (notification == nil || notification.object != window)
            {
                return MetalWindowEvent::refresh;
            }
            if ([notification.name isEqualToString:@"NSWindowDidDeminiaturizeNotification"])
            {
                return MetalWindowEvent::deminiaturized;
            }
            if ([notification.name isEqualToString:@"NSWindowDidChangeOcclusionStateNotification"])
            {
                return MetalWindowEvent::occlusionChanged;
            }
            return MetalWindowEvent::refresh;
        }

        void wakeMetalDrawableWaiter(MetalViewVisibility& visibility) noexcept
        {
            std::shared_ptr<MetalDrawableFetch> waiter;
            {
                std::scoped_lock const waiterLock(visibility.waiterMutex);
                waiter = visibility.waiter.lock();
            }
            if (waiter == nullptr)
            {
                return;
            }
            {
                std::scoped_lock const fetchLock(waiter->mutex);
            }
            waiter->arrived.notify_all();
        }

        void readMetalViewVisibility(MetalViewVisibility& visibility, NSNotification* notification = nil) noexcept
        {
            @autoreleasepool
            {
                id view = nil;
                NSNotification* currentNotification = notification;
                {
                    std::scoped_lock const viewLock(visibility.viewMutex);
                    if (visibility.detached || visibility.view == nil)
                    {
                        return;
                    }
                    if (visibility.readInProgress)
                    {
                        visibility.rereadRequested = true;
                        if (notification != nil)
                        {
                            visibility.pendingNotification = notification;
                        }
                        return;
                    }
                    visibility.readInProgress = true;
                    visibility.activeReaders += 1;
                    view = visibility.view;
                }

                bool notifyWaiter = false;
                constexpr std::uint32_t maxCoalescedRereads = 4;
                for (std::uint32_t pass = 0;; ++pass)
                {
                    id const window = [view valueForKey:@"window"];
                    const auto event = classifyMetalWindowNotification(currentNotification, window);
                    const bool viewHidden = [[view valueForKey:@"hidden"] boolValue];
                    const auto state = readMetalWindowState(window);
                    const auto intervals = readMetalScreenIntervals(window);
                    const auto nowNs = metalNowNs();

                    bool continueLoop = false;
                    bool wakeDetach = false;
                    {
                        std::scoped_lock const viewLock(visibility.viewMutex);
                        if (!visibility.detached)
                        {
                            if (event == MetalWindowEvent::deminiaturized)
                            {
                                visibility.awaitingRestoredOcclusion =
                                    state.occluded && !state.miniaturized && !state.orderedOut;
                                visibility.restoredNs = nowNs;
                            }
                            else if (event == MetalWindowEvent::occlusionChanged || state.miniaturized ||
                                     state.orderedOut || !state.occluded ||
                                     metalElapsedAtLeast(nowNs, visibility.restoredNs, metalRestoredOcclusionGrace))
                            {
                                visibility.awaitingRestoredOcclusion = false;
                            }
                            const bool windowHidden = state.orderedOut || state.miniaturized ||
                                                      (state.occluded && !visibility.awaitingRestoredOcclusion);
                            visibility.viewHidden.store(viewHidden, std::memory_order_release);
                            visibility.windowHidden.store(windowHidden, std::memory_order_release);
                            visibility.onScreen.store(!(viewHidden || windowHidden) && window != nil,
                                                      std::memory_order_release);
                            visibility.minRefreshIntervalNs.store(intervals.minRefreshIntervalNs,
                                                                  std::memory_order_release);
                            visibility.maxRefreshIntervalNs.store(intervals.maxRefreshIntervalNs,
                                                                  std::memory_order_release);
                            visibility.refreshedNs.store(nowNs, std::memory_order_release);
                            notifyWaiter = visibility.hidden();
                        }

                        if (visibility.rereadRequested && !visibility.detached && visibility.view != nil &&
                            pass < maxCoalescedRereads)
                        {
                            visibility.rereadRequested = false;
                            currentNotification = visibility.pendingNotification;
                            visibility.pendingNotification = nil;
                            view = visibility.view;
                            continueLoop = true;
                        }
                        else
                        {
                            visibility.rereadRequested = false;
                            visibility.pendingNotification = nil;
                            visibility.readInProgress = false;
                            visibility.activeReaders -= 1;
                            wakeDetach = visibility.activeReaders == 0;
                        }
                    }
                    if (!continueLoop)
                    {
                        if (wakeDetach)
                        {
                            visibility.detachCv.notify_all();
                        }
                        break;
                    }
                }

                view = nil;
                currentNotification = nil;
                if (notifyWaiter)
                {
                    wakeMetalDrawableWaiter(visibility);
                }
            }
        }

        void observeMetalWindowState(const std::shared_ptr<MetalViewVisibility>& visibility) noexcept
        {
            if (visibility == nullptr)
            {
                return;
            }
            {
                std::scoped_lock const viewLock(visibility->viewMutex);
                if (visibility->detached || visibility->view == nil)
                {
                    return;
                }
            }
            RachisMetalWindowObserver* const observer =
                [[RachisMetalWindowObserver alloc] initWithVisibility:visibility];
            NSNotificationCenter* const center = [NSNotificationCenter defaultCenter];
            for (NSString* name in @[
                     @"NSWindowDidChangeOcclusionStateNotification",
                     @"NSWindowDidMiniaturizeNotification",
                     @"NSWindowDidDeminiaturizeNotification",
                     @"NSWindowDidChangeScreenNotification",
                     @"NSWindowWillCloseNotification",
                     @"NSApplicationDidChangeScreenParametersNotification",
                 ])
            {
                [center addObserver:observer selector:@selector(windowStateChanged:) name:name object:nil];
            }
            const std::weak_ptr<MetalViewVisibility> weak = visibility;
            CFRunLoopObserverRef const runLoopObserver =
                CFRunLoopObserverCreateWithHandler(kCFAllocatorDefault,
                                                   kCFRunLoopBeforeWaiting | kCFRunLoopExit,
                                                   true,
                                                   0,
                                                   ^(CFRunLoopObserverRef, CFRunLoopActivity) {
                                                     if (const auto live = weak.lock(); live != nullptr)
                                                     {
                                                         readMetalViewVisibility(*live);
                                                     }
                                                   });

            bool installed = false;
            {
                std::scoped_lock const viewLock(visibility->viewMutex);
                if (!visibility->detached && visibility->view != nil)
                {
                    visibility->windowObserver = observer;
                    visibility->runLoopObserver = runLoopObserver;
                    if (runLoopObserver != nullptr)
                    {
                        CFRunLoopAddObserver(CFRunLoopGetMain(), runLoopObserver, kCFRunLoopCommonModes);
                    }
                    installed = true;
                }
            }
            if (!installed)
            {
                [center removeObserver:observer];
                if (runLoopObserver != nullptr)
                {
                    CFRunLoopObserverInvalidate(runLoopObserver);
                    CFRelease(runLoopObserver);
                }
            }
        }

        void detachMetalViewVisibility(MetalViewVisibility& visibility) noexcept
        {
            @autoreleasepool
            {
                id observer = nil;
                CFRunLoopObserverRef runLoopObserver = nullptr;
                {
                    std::scoped_lock const viewLock(visibility.viewMutex);
                    visibility.detached = true;
                    visibility.rereadRequested = false;
                    visibility.pendingNotification = nil;
                    visibility.refreshQueued = false;
                    visibility.refreshPostedNs = 0;
                    observer = visibility.windowObserver;
                    visibility.windowObserver = nil;
                    runLoopObserver = visibility.runLoopObserver;
                    visibility.runLoopObserver = nullptr;
                }
                if (observer != nil)
                {
                    [[NSNotificationCenter defaultCenter] removeObserver:observer];
                }
                if (runLoopObserver != nullptr)
                {
                    CFRunLoopRemoveObserver(CFRunLoopGetMain(), runLoopObserver, kCFRunLoopCommonModes);
                    CFRunLoopObserverInvalidate(runLoopObserver);
                    CFRelease(runLoopObserver);
                }
                id view = nil;
                {
                    std::unique_lock viewLock(visibility.viewMutex);
                    visibility.detachCv.wait(viewLock, [&] { return visibility.activeReaders == 0; });
                    view = visibility.view;
                    visibility.view = nil;
                }
                view = nil;
            }
        }

        void refreshMetalViewVisibility(const std::shared_ptr<MetalViewVisibility>& visibility) noexcept
        {
            if (visibility == nullptr)
            {
                return;
            }
            if ([NSThread isMainThread])
            {
                readMetalViewVisibility(*visibility);
                return;
            }
            {
                std::scoped_lock const viewLock(visibility->viewMutex);
                if (visibility->detached || visibility->refreshQueued)
                {
                    return;
                }
                visibility->refreshQueued = true;
                visibility->refreshPostedNs = metalNowNs();
            }
            const std::shared_ptr<MetalViewVisibility> pending = visibility;
            postMetalMainQueue(^{
              readMetalViewVisibility(*pending);
              std::scoped_lock const viewLock(pending->viewMutex);
              pending->refreshPostedNs = 0;
              pending->refreshQueued = false;
            });
        }

        [[nodiscard]] bool metalVisibilityRefreshStalled(const MetalViewVisibility& visibility) noexcept
        {
            std::scoped_lock const viewLock(visibility.viewMutex);
            if (visibility.detached || !visibility.refreshQueued || visibility.refreshPostedNs == 0)
            {
                return false;
            }
            const auto refreshedNs = visibility.refreshedNs.load(std::memory_order_acquire);
            const auto confirmedNs = std::max(visibility.refreshPostedNs, refreshedNs);
            return metalElapsedAtLeast(metalNowNs(), confirmedNs, metalVisibilityBackstop);
        }

        void handleMetalWindowNotification(const std::shared_ptr<MetalViewVisibility>& visibility,
                                           NSNotification* notification) noexcept
        {
            if (visibility == nullptr)
            {
                return;
            }
            if (![NSThread isMainThread])
            {
                refreshMetalViewVisibility(visibility);
                return;
            }
            readMetalViewVisibility(*visibility, notification);
        }

        void pollMetalViewVisibility(const std::shared_ptr<MetalViewVisibility>& visibility) noexcept
        {
            if (visibility == nullptr)
            {
                return;
            }
            const auto refreshedNs = visibility->refreshedNs.load(std::memory_order_acquire);
            if (refreshedNs != 0 && !metalElapsedAtLeast(metalNowNs(), refreshedNs, metalVisibilityBackstop))
            {
                return;
            }
            refreshMetalViewVisibility(visibility);
        }

    } // namespace

    namespace
    {
        class MetalInstanceSurface final : public detail::InstanceSurfaceState
        {
        public:
            MetalInstanceSurface(CAMetalLayer* layer, id view, const SurfaceDesc& desc)
                : InstanceSurfaceState(Backend::metal, desc), layer_(layer), view_(view)
            {
            }
            Result<std::vector<AdapterInfo>> enumerateAdapters() const override
            {
                auto adapters = metal::enumerateAdapters();
                id<MTLDevice> bound = layer_.device;
                if (adapters && bound)
                    std::erase_if(*adapters,
                                  [&](const AdapterInfo& info) { return info.id.value != bound.registryID; });
                return adapters;
            }

        private:
            __strong CAMetalLayer* layer_;
            __strong id view_;
        };
    } // namespace

    Result<std::shared_ptr<detail::InstanceSurfaceState>> createInstanceSurface(const SurfaceDesc& desc)
    {
        const MetalAutoreleasePool pool;
        if (desc.kind != SurfaceKind::caMetalLayer)
            return std::unexpected(
                Error{ErrorCode::unsupported, 0, "A Metal instance surface requires a CAMetalLayer."});
        id layer = (__bridge id)desc.windowHandle;
        id view = (__bridge id)desc.displayHandle;
        if (![layer isKindOfClass:[CAMetalLayer class]] || (view && ![view isKindOfClass:NSClassFromString(@"NSView")]))
            return std::unexpected(
                Error{ErrorCode::invalidArgument, 0, "The surface needs a CAMetalLayer and an optional NSView."});
        return std::make_shared<MetalInstanceSurface>((CAMetalLayer*)layer, view, desc);
    }

    Result<SurfaceHandle> MetalDevice::createSurface(const SurfaceDesc& desc)
    {
        const MetalAutoreleasePool autoreleasePool;
        if (desc.kind != SurfaceKind::caMetalLayer)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::unsupported,
                                    "Metal surfaces require SurfaceKind::caMetalLayer. Selection did not fall back."));
        }
        if (desc.windowHandle == nullptr)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                       "A Metal surface requires a host-owned CAMetalLayer handle."));
        }

        std::shared_ptr<MetalViewVisibility> visibility;
        SurfaceHandle handle{};
        {
            std::scoped_lock const lock(mutex_);
            if (native_ == nullptr || native_->device == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "Metal createSurface requires an active device."));
            }

            @autoreleasepool
            {
                id const layerObject = (__bridge id)desc.windowHandle;
                if (![layerObject isKindOfClass:[CAMetalLayer class]])
                {
                    return std::unexpected(metalSelectionError(
                        ErrorCode::invalidArgument, "The Metal surface window handle is not a CAMetalLayer."));
                }
                CAMetalLayer* const layer = (CAMetalLayer*)layerObject;
                if (layer.device != nil && layer.device != native_->device)
                {
                    return std::unexpected(metalSelectionError(
                        ErrorCode::invalidArgument, "The CAMetalLayer is bound to a different Metal device."));
                }

                if (desc.displayHandle != nullptr)
                {
                    Class const viewClass = NSClassFromString(@"NSView");
                    id const viewObject = (__bridge id)desc.displayHandle;
                    if (viewClass == nil || ![viewObject isKindOfClass:viewClass])
                    {
                        return std::unexpected(metalSelectionError(
                            ErrorCode::invalidArgument, "The Metal surface display handle is not an NSView."));
                    }
                    visibility = std::make_shared<MetalViewVisibility>();
                    visibility->view = viewObject;
                }

                auto record = std::make_shared<MetalSurfaceRecord>();
                record->layer = layer;
                record->viewVisibility = visibility;
                record->label = std::string(desc.label);
                auto created = native_->surfaces.emplace(std::move(record));
                if (!created)
                {
                    return std::unexpected(std::move(created.error()));
                }
                handle = *created;
            }
        }
        observeMetalWindowState(visibility);
        refreshMetalViewVisibility(visibility);
        return handle;
    }

    namespace
    {

        [[nodiscard]] bool metalSurfaceIsHidden(const MetalSurfaceRecord& surface) noexcept
        {
            if (surface.layer == nil)
            {
                return true;
            }
            const auto size = surface.layer.drawableSize;
            if (!(size.width >= 1.0) || !(size.height >= 1.0))
            {
                return true;
            }
            if (surface.viewVisibility == nullptr)
            {
                return false;
            }
            const auto& visibility = surface.viewVisibility;
            if ([NSThread isMainThread])
            {
                readMetalViewVisibility(*visibility);
                return visibility->hidden();
            }
            pollMetalViewVisibility(visibility);
            if (!visibility->hidden())
            {
                return false;
            }
            const auto refreshedNs = visibility->refreshedNs.load(std::memory_order_acquire);
            if (refreshedNs == 0 || metalElapsedAtLeast(metalNowNs(), refreshedNs, metalHiddenRefreshInterval))
            {
                refreshMetalViewVisibility(visibility);
            }
            return visibility->hidden();
        }

        [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> metalLayerBackingPixels(CAMetalLayer* layer) noexcept
        {
            if (layer == nil)
            {
                return {0, 0};
            }
            const auto size = layer.drawableSize;
            return {
                size.width > 0.0 ? static_cast<std::uint32_t>(size.width) : 0,
                size.height > 0.0 ? static_cast<std::uint32_t>(size.height) : 0,
            };
        }

        [[nodiscard]] constexpr std::uint32_t metalDrawableCount(const SwapchainDesc& desc) noexcept
        {
            if (desc.imageCount == 1)
            {
                // Older clients requested a single image before the native drawable range was exposed.
                return desc.presentMode == PresentMode::immediate ? 2 : 3;
            }
            return desc.imageCount;
        }

        class MetalLayerTransaction final
        {
        public:
            MetalLayerTransaction() noexcept
            {
                [CATransaction begin];
                [CATransaction setDisableActions:YES];
            }

            ~MetalLayerTransaction()
            {
                [CATransaction commit];
            }

            MetalLayerTransaction(const MetalLayerTransaction&) = delete;
            MetalLayerTransaction& operator=(const MetalLayerTransaction&) = delete;
            MetalLayerTransaction(MetalLayerTransaction&&) = delete;
            MetalLayerTransaction& operator=(MetalLayerTransaction&&) = delete;
        };

        void applyMetalPresentMode(CAMetalLayer* layer, const SwapchainDesc& desc) noexcept
        {
            layer.displaySyncEnabled = desc.presentMode == PresentMode::immediate ? NO : YES;
            layer.maximumDrawableCount = metalDrawableCount(desc);
        }

        void applyMetalSwapchainLayer(CAMetalLayer* layer, const SwapchainDesc& desc) noexcept
        {
            layer.pixelFormat = metalPixelFormat(desc.format);
            layer.framebufferOnly =
                hasAny(desc.usage, TextureUsage::copySource) || !desc.viewFormats.empty() ? NO : YES;
            layer.opaque = YES;
            layer.drawableSize = CGSizeMake(static_cast<CGFloat>(desc.width), static_cast<CGFloat>(desc.height));
            layer.allowsNextDrawableTimeout = YES;
            applyMetalPresentMode(layer, desc);
            auto* const srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            if (srgb != nullptr)
            {
                layer.colorspace = srgb;
                CGColorSpaceRelease(srgb);
            }
        }

    } // namespace

    Result<SurfaceCapabilities> MetalDevice::querySurfaceCapabilities(SurfaceHandle surface) const
    {
        const MetalAutoreleasePool autoreleasePool;
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr || native_->device == nil)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                       "Metal querySurfaceCapabilities requires an active device."));
        }
        const auto* found = native_->surfaces.find(surface);
        if (found == nullptr || *found == nullptr || (*found)->layer == nil)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                       "The surface handle is not a live Metal CAMetalLayer."));
        }

        @autoreleasepool
        {
            CAMetalLayer* const layer = (*found)->layer;
            const auto maxDim = capabilities_.limits.maxTextureDimension2D;
            const bool hidden = metalSurfaceIsHidden(**found);
            const auto backing = metalLayerBackingPixels(layer);
            bool suspended = false;
            native_->swapchains.forEach([&](SwapchainHandle, std::shared_ptr<MetalSwapchainRecord>& record) {
                if (record != nullptr && record->surface == surface &&
                    (record->desc.width == 0 || record->desc.height == 0))
                {
                    suspended = true;
                }
            });
            SurfaceCapabilities caps{};
            caps.minImageCount = 2;
            caps.maxImageCount = 3;
            caps.minWidth = 1;
            caps.minHeight = 1;
            caps.maxWidth = maxDim;
            caps.maxHeight = maxDim;
            caps.preferredWidth = (hidden || suspended) ? 0 : backing.first;
            caps.preferredHeight = (hidden || suspended) ? 0 : backing.second;
            caps.usages = TextureUsage::renderTarget | TextureUsage::copySource;
            caps.presentModes = PresentModeMask::fifo | PresentModeMask::immediate;
            caps.formats = {
                SurfaceFormat{.format = Format::bgra8Unorm, .colorSpace = SurfaceColorSpace::srgbNonlinear},
                SurfaceFormat{.format = Format::bgra8UnormSrgb, .colorSpace = SurfaceColorSpace::srgbNonlinear},
            };
            return caps;
        }
    }

    Status MetalDevice::destroySurface(SurfaceHandle surface)
    {
        const MetalAutoreleasePool autoreleasePool;
        std::shared_ptr<MetalViewVisibility> visibility;
        {
            std::scoped_lock const lock(mutex_);
            if (native_ == nullptr)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "Metal destroySurface requires an active device."));
            }
            auto* found = native_->surfaces.find(surface);
            if (found == nullptr || *found == nullptr)
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                           "The surface handle is not a live Metal CAMetalLayer."));
            }
            if ((*found)->swapchainClaimed)
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidState, "A Metal surface with a live swapchain cannot be destroyed."));
            }
            visibility = std::move((*found)->viewVisibility);
            if (!native_->surfaces.erase(surface))
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                           "The surface handle is not a live Metal CAMetalLayer."));
            }
        }
        if (visibility != nullptr)
        {
            detachMetalViewVisibility(*visibility);
        }
        return {};
    }

    namespace
    {

        void dropSwapchainView(MetalDeviceNative& native, TextureViewHandle& handle) noexcept
        {
            if (!handle.isValid())
            {
                return;
            }
            if (auto* view = native.views.find(handle); view != nullptr)
            {
                if (auto* texture = native.textures.find(view->texture); texture != nullptr && texture->liveViews > 0)
                {
                    texture->liveViews -= 1;
                }
                static_cast<void>(native.views.erase(handle));
            }
            handle = {};
        }

        void dropAcquiredSwapchainLease(MetalDeviceNative& native, MetalSwapchainRecord& record) noexcept
        {
            dropSwapchainView(native, record.formatView);
            dropSwapchainView(native, record.view);
            if (record.texture.isValid())
            {
                static_cast<void>(native.textures.erase(record.texture));
                record.texture = {};
            }
            record.drawable = nil;
            record.acquired = false;
            record.leaseDroppedByHostClose = false;
            record.currentAcquireId.store(0, std::memory_order_release);
            record.waitedDrawableToken.store(nullptr, std::memory_order_release);
        }

        struct MetalSwapchainOperationLock final
        {
            std::shared_ptr<MetalSwapchainRecord> record;
            std::unique_lock<rachis::detail::TimedMutex> lock;
        };

        [[nodiscard]] MetalSwapchainOperationLock lockMetalSwapchainOperations(
            rachis::detail::TimedMutex& deviceMutex,
            const std::shared_ptr<MetalDeviceNative>& native,
            SwapchainHandle swapchain)
        {
            MetalSwapchainOperationLock operation;
            {
                std::scoped_lock const lock(deviceMutex);
                if (native != nullptr)
                {
                    if (auto* found = native->swapchains.find(swapchain); found != nullptr)
                    {
                        operation.record = *found;
                    }
                }
            }
            if (operation.record != nullptr)
            {
                operation.lock = std::unique_lock(operation.record->operationMutex);
            }
            return operation;
        }

        [[nodiscard]] std::optional<MetalSwapchainOperationLock> lockMetalSwapchainOperations(
            rachis::detail::TimedMutex& deviceMutex,
            const std::shared_ptr<MetalDeviceNative>& native,
            SwapchainHandle swapchain,
            const detail::AcquireDeadline& deadline)
        {
            MetalSwapchainOperationLock operation;
            {
                const auto lock = deadline.lock(deviceMutex);
                if (!lock.owns_lock())
                {
                    return std::nullopt;
                }
                if (native != nullptr)
                {
                    if (auto* found = native->swapchains.find(swapchain); found != nullptr)
                    {
                        operation.record = *found;
                    }
                }
            }
            if (operation.record != nullptr)
            {
                operation.lock = deadline.lock(operation.record->operationMutex);
                if (!operation.lock.owns_lock())
                {
                    return std::nullopt;
                }
            }
            return operation;
        }

    } // namespace

#ifdef RACHIS_TESTING
    void* MetalDevice::nativeMetalDeviceHandle() const noexcept
    {
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr || native_->device == nil)
        {
            return nullptr;
        }
        return (__bridge void*)native_->device;
    }

    Status MetalDevice::notifySurfaceHostCloseForTesting(SurfaceHandle surface)
    {
        std::shared_ptr<MetalViewVisibility> visibility;
        {
            std::scoped_lock const lock(mutex_);
            if (native_ == nullptr)
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                           "Metal surface host close requires an active device."));
            }
            auto* found = native_->surfaces.find(surface);
            if (found == nullptr || *found == nullptr)
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                           "The surface handle is not a live Metal CAMetalLayer."));
            }
            @autoreleasepool
            {
                native_->swapchains.forEach([&](SwapchainHandle, std::shared_ptr<MetalSwapchainRecord>& record) {
                    if (record != nullptr && record->surface == surface)
                    {
                        discardMetalDrawableFetch(record->drawableFetch);
                        if (record->acquired)
                        {
                            dropAcquiredSwapchainLease(*native_, *record);
                            record->leaseDroppedByHostClose = true;
                        }
                    }
                });
                visibility = std::move((*found)->viewVisibility);
                if (!native_->surfaces.erase(surface))
                {
                    return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                               "The surface handle is not a live Metal CAMetalLayer."));
                }
            }
        }
        if (visibility != nullptr)
        {
            detachMetalViewVisibility(*visibility);
        }
        return {};
    }
#endif

    namespace
    {

        [[nodiscard]] std::optional<std::uint32_t> drawableSlot(const MetalSwapchainRecord& record,
                                                                std::uint64_t resourceId)
        {
            std::optional<std::uint32_t> oldest;
            for (std::uint32_t index = 0; index < metalDrawableCount(record.desc); ++index)
            {
                if (std::ranges::any_of(record.inFlight,
                                        [&](const auto& present) { return present.imageIndex == index; }))
                {
                    continue;
                }
                const auto& slot = record.drawableSlots[index];
                if (slot.lastAcquireId != 0 && slot.resourceId == resourceId)
                {
                    return index;
                }
                if (!oldest || slot.lastAcquireId < record.drawableSlots[*oldest].lastAcquireId)
                {
                    oldest = index;
                }
            }
            return oldest;
        }

        [[nodiscard]] Result<AcquiredSwapchainImage> publishAcquiredDrawable(MetalDeviceNative& native,
                                                                             MetalSwapchainRecord& record,
                                                                             SwapchainHandle swapchain,
                                                                             id<CAMetalDrawable> drawable)
        {
            id<MTLTexture> const texture = drawable.texture;
            if (texture == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::nativeFailure, "CAMetalDrawable.texture was nil after acquire."));
            }
            const auto width = static_cast<std::uint32_t>(texture.width);
            const auto height = static_cast<std::uint32_t>(texture.height);
            const auto resourceId = texture.gpuResourceID._impl;
            const auto imageIndex = drawableSlot(record, resourceId);
            if (!imageIndex)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::notReady, "All swapchain image slots are still in flight."));
            }
            const auto acquireId = record.lastAcquireId + 1;
            MetalTextureRecord textureRecord{};
            textureRecord.owner = std::make_shared<MetalTextureOwner>();
            textureRecord.owner->texture = texture;
            textureRecord.texture = texture;
            textureRecord.desc = TextureDesc{
                .dimension = TextureDimension::texture2D,
                .width = width,
                .height = height,
                .format = record.desc.format,
                .usage = record.desc.usage,
            };
            textureRecord.viewFormats = record.viewFormats;
            textureRecord.swapchainImage = true;
            textureRecord.drawable = drawable;
            textureRecord.swapchain = swapchain;
            textureRecord.swapchainAcquireId = acquireId;
            auto textureHandle = native.textures.emplace(std::move(textureRecord));
            if (!textureHandle)
            {
                return std::unexpected(std::move(textureHandle.error()));
            }
            MetalTextureViewRecord viewRecord{};
            viewRecord.owner = std::make_shared<MetalTextureOwner>();
            viewRecord.owner->texture = texture;
            viewRecord.parent = native.textures.find(*textureHandle)->owner;
            viewRecord.view = texture;
            viewRecord.texture = *textureHandle;
            viewRecord.swapchainView = true;
            viewRecord.desc = TextureViewDesc{
                .texture = *textureHandle,
                .usage = TextureViewUsage::renderTarget,
                .dimension = TextureViewDimension::texture2D,
                .format = record.desc.format,
            };
            auto viewHandle = native.views.emplace(std::move(viewRecord));
            if (!viewHandle)
            {
                static_cast<void>(native.textures.erase(*textureHandle));
                return std::unexpected(std::move(viewHandle.error()));
            }
            native.textures.find(*textureHandle)->liveViews = 1;
            TextureViewHandle formatViewHandle{};
            if (!record.viewFormats.empty())
            {
                const auto viewFormat = record.viewFormats.front();
                id<MTLTexture> const formatTexture =
                    [texture newTextureViewWithPixelFormat:metalPixelFormat(viewFormat)];
                Result<TextureViewHandle> formatView = std::unexpected(metalSelectionError(
                    ErrorCode::nativeFailure, "newTextureViewWithPixelFormat failed for a swapchain drawable."));
                if (formatTexture != nil)
                {
                    MetalTextureViewRecord formatRecord{};
                    formatRecord.owner = std::make_shared<MetalTextureOwner>();
                    formatRecord.owner->texture = formatTexture;
                    formatRecord.parent = native.textures.find(*textureHandle)->owner;
                    formatRecord.view = formatTexture;
                    formatRecord.texture = *textureHandle;
                    formatRecord.swapchainView = true;
                    formatRecord.desc = TextureViewDesc{
                        .texture = *textureHandle,
                        .usage = TextureViewUsage::renderTarget,
                        .dimension = TextureViewDimension::texture2D,
                        .format = viewFormat,
                    };
                    formatView = native.views.emplace(std::move(formatRecord));
                }
                if (!formatView)
                {
                    static_cast<void>(native.views.erase(*viewHandle));
                    static_cast<void>(native.textures.erase(*textureHandle));
                    return std::unexpected(std::move(formatView.error()));
                }
                formatViewHandle = *formatView;
                native.textures.find(*textureHandle)->liveViews += 1;
            }
            record.drawable = drawable;
            record.texture = *textureHandle;
            record.view = *viewHandle;
            record.formatView = formatViewHandle;
            record.acquired = true;
            record.drawableSlots[*imageIndex] = {.resourceId = resourceId, .lastAcquireId = acquireId};
            record.acquiredImageIndex = *imageIndex;
            record.lastAcquireId = acquireId;
            record.currentAcquireId.store(acquireId, std::memory_order_release);
            record.waitedDrawableToken.store(nullptr, std::memory_order_release);
            record.lastAcquireNs = metalNowNs();
            return AcquiredSwapchainImage{
                .texture = *textureHandle,
                .renderTargetView = *viewHandle,
                .viewFormatRenderTargetView = formatViewHandle,
                .initialLayout = TextureLayout::present,
                .requiredFinalLayout = TextureLayout::present,
                .contentsDefined = false,
                .imageIndex = *imageIndex,
                .width = width,
                .height = height,
                .format = record.desc.format,
                .colorSpace = record.desc.colorSpace,
                .generation = record.generation,
            };
        }

    } // namespace

    Result<SwapchainHandle> MetalDevice::createSwapchain(const SwapchainDesc& desc)
    {
        const MetalAutoreleasePool autoreleasePool;
        if (auto blocked = requireActive(); !blocked)
        {
            return std::unexpected(std::move(blocked.error()));
        }
        if (desc.presentMode != PresentMode::fifo && desc.presentMode != PresentMode::immediate)
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidArgument, "A swapchain present mode must be a valid portable enumerator."));
        }

        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr || native_->device == nil)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "Metal createSwapchain requires an active device."));
        }
        auto* surfaceFound = native_->surfaces.find(desc.surface);
        if (surfaceFound == nullptr || *surfaceFound == nullptr || (*surfaceFound)->layer == nil)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                       "The surface handle is not a live Metal CAMetalLayer."));
        }
        auto& surface = **surfaceFound;
        if (surface.swapchainClaimed)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "A Metal surface can own only one live swapchain."));
        }
        bool layerClaimed = false;
        native_->surfaces.forEach([&](SurfaceHandle, std::shared_ptr<MetalSurfaceRecord>& other) {
            if (other != nullptr && other.get() != &surface && other->swapchainClaimed && other->layer == surface.layer)
            {
                layerClaimed = true;
            }
        });
        if (layerClaimed)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "The native window already has a live swapchain."));
        }

        const auto drawable = surface.layer.drawableSize;
        const auto maxDim = capabilities_.limits.maxTextureDimension2D;
        if (desc.width == 0 || desc.height == 0 || desc.width > maxDim || desc.height > maxDim ||
            desc.imageCount == 0 || desc.imageCount > 3 || !hasAny(desc.usage, TextureUsage::renderTarget))
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidArgument,
                "A swapchain requires a supported non-empty extent and image count plus render-target usage."));
        }
        static_cast<void>(drawable);
        const bool formatSupported = desc.format == Format::bgra8Unorm || desc.format == Format::bgra8UnormSrgb;
        const auto usageBits = static_cast<std::uint32_t>(desc.usage);
        const auto allowedUsage = static_cast<std::uint32_t>(TextureUsage::renderTarget | TextureUsage::copySource);
        const bool usageSupported = hasAny(desc.usage, TextureUsage::renderTarget) && (usageBits & ~allowedUsage) == 0;
        if (!formatSupported || desc.colorSpace != SurfaceColorSpace::srgbNonlinear || !usageSupported)
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::unsupported,
                "The swapchain format, color space, present mode, or usage is not supported by this surface."));
        }
        if (auto viewFormats = rachis::detail::validateSwapchainViewFormats(desc, capabilities_.swapchainViewFormats);
            !viewFormats)
        {
            return std::unexpected(std::move(viewFormats.error()));
        }

        @autoreleasepool
        {
            CAMetalLayer* const layer = surface.layer;
            if (layer.device != nil && layer.device != native_->device)
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidArgument,
                                                           "The CAMetalLayer is bound to a different Metal device."));
            }
            auto record = std::make_shared<MetalSwapchainRecord>();
            record->surface = desc.surface;
            record->desc = desc;
            record->label = std::string(desc.label);
            record->desc.label = record->label;
            rachis::detail::retainSwapchainViewFormats(record->desc, record->viewFormats);
            auto handle = native_->swapchains.emplace(std::move(record));
            if (!handle)
            {
                return std::unexpected(std::move(handle.error()));
            }
            const MetalLayerTransaction transaction;
            layer.device = native_->device;
            applyMetalSwapchainLayer(layer, desc);
            if (!surface.label.empty())
            {
                layer.name = [[NSString alloc] initWithBytes:surface.label.data()
                                                      length:surface.label.size()
                                                    encoding:NSUTF8StringEncoding];
            }
            surface.swapchainClaimed = true;
            return handle;
        }
    }

    Status MetalDevice::destroySwapchain(SwapchainHandle swapchain)
    {
        const MetalAutoreleasePool autoreleasePool;
        const auto operation = lockMetalSwapchainOperations(mutex_, native_, swapchain);
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "Metal destroySwapchain requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        auto& record = **found;
        if (record.acquired)
        {
            dropAcquiredSwapchainLease(*native_, record);
        }
        discardMetalDrawableFetch(record.drawableFetch);
        if (record.inFlightPresents != 0 && native_->queueGate != nullptr &&
            !native_->nativeLost.load(std::memory_order_acquire))
        {
            const std::scoped_lock gateLock(native_->queueGate->mutex);
            auto drained = drainMetalQueue(*native_, native_->timelines[metalQueueIndex(QueueType::graphics)]);
            if (drained)
            {
                retireMetalPresents(*native_);
            }
            else if (!native_->nativeLost.load(std::memory_order_acquire))
            {
                return drained;
            }
        }
        if (record.inFlightPresents != 0 && !native_->nativeLost.load(std::memory_order_acquire))
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidState, "A Metal swapchain cannot be destroyed while presents are in flight."));
        }
        if (auto* surface = native_->surfaces.find(record.surface); surface != nullptr && *surface != nullptr)
        {
            (*surface)->swapchainClaimed = false;
        }
        if (!native_->swapchains.erase(swapchain))
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        return {};
    }

    Status MetalDevice::resizeSwapchain(SwapchainHandle swapchain, std::uint32_t width, std::uint32_t height)
    {
        const MetalAutoreleasePool autoreleasePool;
        if (auto blocked = requireActive(); !blocked)
        {
            return std::unexpected(std::move(blocked.error()));
        }
#ifdef RACHIS_TESTING
        if (auto injected = consumeInjectedMetalPresentLoss(*this); !injected)
        {
            return std::unexpected(std::move(injected.error()));
        }
#endif
        const auto operation = lockMetalSwapchainOperations(mutex_, native_, swapchain);
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "Metal resizeSwapchain requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        auto& record = **found;
        if (record.acquired)
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidState, "Cancel the acquired drawable before resizing a Metal swapchain."));
        }
        const auto maxDim = capabilities_.limits.maxTextureDimension2D;
        if ((width != 0 && width > maxDim) || (height != 0 && height > maxDim) || (width == 0) != (height == 0))
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument,
                                    "A swapchain resize requires a supported extent or a zero-by-zero suspend."));
        }
        if (record.generation == std::numeric_limits<std::uint64_t>::max())
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::resourceExhausted, "Swapchain generations are exhausted."));
        }
        auto feedback = std::make_shared<MetalPresentationFeedback>();
        record.desc.width = width;
        record.desc.height = height;
        discardMetalDrawableFetch(record.drawableFetch);
        record.leaseDroppedByHostClose = false;
        ++record.generation;
        record.drawableSlots = {};
        record.submittedPresentationSequence = 0;
        record.presentationFeedback = std::move(feedback);
        if (auto* surface = native_->surfaces.find(record.surface);
            surface != nullptr && *surface != nullptr && (*surface)->layer != nil)
        {
            const MetalLayerTransaction transaction;
            (*surface)->layer.drawableSize = CGSizeMake(static_cast<CGFloat>(width), static_cast<CGFloat>(height));
            applyMetalPresentMode((*surface)->layer, record.desc);
        }
        return {};
    }

    namespace
    {

        [[nodiscard]] Result<std::pair<std::shared_ptr<MetalSwapchainRecord>, CAMetalLayer*>>
        validateMetalSwapchainAcquirable(const std::shared_ptr<MetalDeviceNative>& native, SwapchainHandle swapchain)
        {
            if (native == nullptr || native->device == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "Metal acquireNextImage requires an active device."));
            }
            retireMetalPresents(*native);
            auto* found = native->swapchains.find(swapchain);
            if (found == nullptr || *found == nullptr)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
            }
            auto& record = **found;
            if (record.acquired)
            {
                return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                           "A Metal swapchain already has an acquired drawable."));
            }
            auto* surface = native->surfaces.find(record.surface);
            if (surface == nullptr || *surface == nullptr || (*surface)->layer == nil)
            {
                discardMetalDrawableFetch(record.drawableFetch);
                return std::unexpected(metalSelectionError(
                    ErrorCode::notReady, "The Metal surface is detached or destroyed and is no longer presentable."));
            }
            if (record.desc.width == 0 || record.desc.height == 0)
            {
                discardMetalDrawableFetch(record.drawableFetch);
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidState, "A minimized or zero-extent Metal swapchain cannot acquire a drawable."));
            }
            if (metalSurfaceIsHidden(**surface))
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::notReady,
                    "The Metal surface is hidden or occluded; acquire did not wait on nextDrawable."));
            }
            const auto live = metalLayerBackingPixels((*surface)->layer);
            if (live.first != record.desc.width || live.second != record.desc.height)
            {
                discardMetalDrawableFetch(record.drawableFetch);
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "The swapchain surface is out of date."));
            }
            return std::pair{*found, (*surface)->layer};
        }

#ifdef RACHIS_TESTING
        [[nodiscard]] Status consumeInjectedMetalDrawableFailure()
        {
            bool failAcquire = false;
            {
                std::scoped_lock const testLock(metalTestingState().mutex);
                failAcquire = metalTestingState().failNextDrawable;
                metalTestingState().failNextDrawable = false;
            }
            if (failAcquire)
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::notReady, "Injected Metal drawable acquire timeout. Selection did not fall back."));
            }
            return {};
        }

        void holdInjectedMetalDrawableAcquire()
        {
            std::shared_ptr<MetalCommitFeedbackGate> gate;
            {
                std::scoped_lock const testLock(metalTestingState().mutex);
                gate = std::move(metalTestingState().nextDrawableAcquireGate);
            }
            if (gate != nullptr)
            {
                gate->waitUntilReleased();
            }
        }
#endif

        [[nodiscard]] id<CAMetalDrawable> nextMetalDrawable(CAMetalLayer* layer)
        {
#ifdef RACHIS_TESTING
            holdInjectedMetalDrawableAcquire();
            if (test::injectedNilNextDrawable().load(std::memory_order_acquire))
            {
                return nil;
            }
#endif
            @autoreleasepool
            {
                return [layer nextDrawable];
            }
        }

        [[nodiscard]] std::shared_ptr<MetalDrawableFetch> startMetalDrawableFetch(CAMetalLayer* layer)
        {
            auto fetch = std::make_shared<MetalDrawableFetch>();
            fetch->startedNs = metalNowNs();
            const std::shared_ptr<MetalDrawableFetch> pending = fetch;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
              bool discarded = false;
              @autoreleasepool
              {
                  id<CAMetalDrawable> drawable = nextMetalDrawable(layer);
                  {
                      std::scoped_lock const fetchLock(pending->mutex);
                      if (pending->orphaned)
                      {
                          discarded = drawable != nil;
                      }
                      else
                      {
                          pending->drawable = drawable;
                      }
                      pending->done = true;
                  }
                  drawable = nil;
              }
#ifdef RACHIS_TESTING
              if (discarded)
              {
                  test::discardedOrphanDrawables().fetch_add(1, std::memory_order_relaxed);
              }
#else
              static_cast<void>(discarded);
#endif
              pending->arrived.notify_all();
            });
            return fetch;
        }

        class MetalStrictTimer final
        {
        public:
            MetalStrictTimer(std::chrono::nanoseconds delay,
                             std::chrono::nanoseconds interval,
                             dispatch_block_t handler)
                : timer_(dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,
                                                0,
                                                DISPATCH_TIMER_STRICT,
                                                dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0)))
            {
                if (timer_ == nil)
                {
                    return;
                }
                dispatch_source_set_event_handler(timer_, handler);
                dispatch_source_set_timer(timer_,
                                          dispatch_time(DISPATCH_TIME_NOW, delay.count()),
                                          interval.count() == 0 ? DISPATCH_TIME_FOREVER
                                                                : static_cast<std::uint64_t>(interval.count()),
                                          0);
                dispatch_resume(timer_);
            }

            ~MetalStrictTimer()
            {
                if (timer_ != nil)
                {
                    dispatch_source_cancel(timer_);
                }
            }

            MetalStrictTimer(const MetalStrictTimer&) = delete;
            MetalStrictTimer& operator=(const MetalStrictTimer&) = delete;
            MetalStrictTimer(MetalStrictTimer&&) = delete;
            MetalStrictTimer& operator=(MetalStrictTimer&&) = delete;

            [[nodiscard]] bool armed() const noexcept
            {
                return timer_ != nil;
            }

        private:
            dispatch_source_t timer_ = nil;
        };

        class MetalDrawableWaiter final
        {
        public:
            MetalDrawableWaiter(std::shared_ptr<MetalViewVisibility> visibility,
                                const std::shared_ptr<MetalDrawableFetch>& fetch)
                : visibility_(std::move(visibility))
            {
                if (visibility_ != nullptr)
                {
                    std::scoped_lock const waiterLock(visibility_->waiterMutex);
                    visibility_->waiter = fetch;
                }
            }

            ~MetalDrawableWaiter()
            {
                if (visibility_ != nullptr)
                {
                    std::scoped_lock const waiterLock(visibility_->waiterMutex);
                    visibility_->waiter.reset();
                }
            }

            MetalDrawableWaiter(const MetalDrawableWaiter&) = delete;
            MetalDrawableWaiter& operator=(const MetalDrawableWaiter&) = delete;
            MetalDrawableWaiter(MetalDrawableWaiter&&) = delete;
            MetalDrawableWaiter& operator=(MetalDrawableWaiter&&) = delete;

            [[nodiscard]] bool hidden() const noexcept
            {
                return visibility_ != nullptr && visibility_->hidden();
            }

            [[nodiscard]] const std::shared_ptr<MetalViewVisibility>& visibility() const noexcept
            {
                return visibility_;
            }

        private:
            std::shared_ptr<MetalViewVisibility> visibility_;
        };

        enum class MetalDrawableWaitOutcome : std::uint8_t
        {
            arrived,
            hidden,
            timedOut,
            visibilityUnconfirmed,
        };

        [[nodiscard]] MetalDrawableWaitOutcome waitForMetalDrawableUnbounded(
            const std::shared_ptr<MetalDrawableFetch>& fetch, const MetalDrawableWaiter& waiter)
        {
            const auto& visibility = waiter.visibility();
            std::unique_lock fetchLock(fetch->mutex);
            if (visibility == nullptr)
            {
                fetch->arrived.wait(fetchLock, [&] { return fetch->done; });
                return MetalDrawableWaitOutcome::arrived;
            }
            for (;;)
            {
                if (fetch->arrived.wait_for(
                        fetchLock, metalVisibilityBackstop, [&] { return fetch->done || waiter.hidden(); }))
                {
                    return fetch->done ? MetalDrawableWaitOutcome::arrived : MetalDrawableWaitOutcome::hidden;
                }
                fetchLock.unlock();
                if (![NSThread isMainThread] && metalVisibilityRefreshStalled(*visibility))
                {
                    return MetalDrawableWaitOutcome::visibilityUnconfirmed;
                }
                refreshMetalViewVisibility(visibility);
                fetchLock.lock();
            }
        }

        [[nodiscard]] MetalDrawableWaitOutcome waitForMetalDrawableFetch(
            const std::shared_ptr<MetalDrawableFetch>& fetch,
            const detail::AcquireDeadline& deadline,
            std::shared_ptr<MetalViewVisibility> visibility)
        {
            const MetalDrawableWaiter waiter(std::move(visibility), fetch);
            {
                std::scoped_lock const fetchLock(fetch->mutex);
                if (fetch->done)
                {
                    return MetalDrawableWaitOutcome::arrived;
                }
                if (waiter.hidden())
                {
                    return MetalDrawableWaitOutcome::hidden;
                }
                if (deadline.expired())
                {
                    return MetalDrawableWaitOutcome::timedOut;
                }
            }
            if (deadline.remaining() == std::chrono::nanoseconds::max())
            {
                return waitForMetalDrawableUnbounded(fetch, waiter);
            }
            const auto left = deadline.remaining();
            if (left == std::chrono::nanoseconds::zero())
            {
                std::scoped_lock const fetchLock(fetch->mutex);
                if (fetch->done)
                {
                    return MetalDrawableWaitOutcome::arrived;
                }
                return waiter.hidden() ? MetalDrawableWaitOutcome::hidden : MetalDrawableWaitOutcome::timedOut;
            }
            const auto expired = std::make_shared<std::atomic_bool>(false);
            const std::shared_ptr<MetalDrawableFetch> pending = fetch;
            const MetalStrictTimer alarm(left, std::chrono::nanoseconds::zero(), ^{
              {
                  std::scoped_lock const fetchLock(pending->mutex);
                  expired->store(true, std::memory_order_release);
              }
              pending->arrived.notify_all();
            });
            std::unique_lock fetchLock(fetch->mutex);
            while (!fetch->done && !expired->load(std::memory_order_acquire) && !deadline.expired() && !waiter.hidden())
            {
                static_cast<void>(fetch->arrived.wait_for(fetchLock, deadline.remaining()));
            }
            if (fetch->done)
            {
                return MetalDrawableWaitOutcome::arrived;
            }
            return waiter.hidden() ? MetalDrawableWaitOutcome::hidden : MetalDrawableWaitOutcome::timedOut;
        }

        [[nodiscard]] Result<TimelinePointStatus> waitForMetalValueStrictly(const MetalDeviceNative& native,
                                                                            MetalQueueTimeline& timeline,
                                                                            std::uint64_t value,
                                                                            const detail::AcquireDeadline& deadline)
        {
            auto status = queryMetalValue(native, timeline, value);
            if (!status || *status == TimelinePointStatus::complete || deadline.expired())
            {
                return status;
            }
            dispatch_semaphore_t const tick = dispatch_semaphore_create(0);
            const MetalStrictTimer ticker(std::chrono::milliseconds(1), std::chrono::milliseconds(1), ^{
              dispatch_semaphore_signal(tick);
            });
            for (;;)
            {
                const auto left = static_cast<std::int64_t>(std::min<std::uint64_t>(
                    deadline.remainingNs(), static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())));
                static_cast<void>(dispatch_semaphore_wait(tick, dispatch_time(DISPATCH_TIME_NOW, left)));
                status = queryMetalValue(native, timeline, value);
                if (!status || *status == TimelinePointStatus::complete || deadline.expired())
                {
                    return status;
                }
            }
        }

        [[nodiscard]] bool metalDrawableFits(id<CAMetalDrawable> drawable, const MetalSwapchainRecord& record)
        {
            id<MTLTexture> const texture = drawable.texture;
            return texture != nil && texture.width == record.desc.width && texture.height == record.desc.height;
        }

        [[nodiscard]] Status validateMetalDrawableWaitOutcome(const std::shared_ptr<MetalDeviceNative>& native,
                                                              const MetalSwapchainRecord& record,
                                                              SwapchainHandle swapchain)
        {
            if (native == nullptr || native->device == nil)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "Metal acquireNextImage requires an active device."));
            }
            const auto* found = native->swapchains.find(swapchain);
            if (found == nullptr || found->get() != &record)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
            }
            const auto* surface = native->surfaces.find(record.surface);
            if (surface == nullptr || *surface == nullptr || (*surface)->layer == nil)
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::notReady, "The Metal surface is detached or destroyed and is no longer presentable."));
            }
            return {};
        }

        constexpr auto metalDrawableStarvationBound = std::chrono::milliseconds(100);
        constexpr auto metalStarvedDrawableGrace = std::chrono::milliseconds(10);

        [[nodiscard]] std::chrono::nanoseconds metalDrawableStarvationWait(const MetalDrawableFetch& fetch,
                                                                           const MetalViewVisibility* visibility,
                                                                           std::uint64_t poolFreedNs) noexcept
        {
            auto bound = std::chrono::nanoseconds(metalDrawableStarvationBound);
            if (visibility != nullptr)
            {
                const auto refresh =
                    std::chrono::nanoseconds(visibility->maxRefreshIntervalNs.load(std::memory_order_acquire));
                bound = std::clamp(3 * refresh, bound, std::chrono::nanoseconds(std::chrono::seconds(1)));
            }
            const auto startedNs = std::max(fetch.startedNs, poolFreedNs);
            const auto nowNs = metalNowNs();
            const auto waitedNs = nowNs > startedNs ? nowNs - startedNs : 0;
            const auto boundNs = static_cast<std::uint64_t>(bound.count());
            const auto remaining = waitedNs >= boundNs
                                       ? std::chrono::nanoseconds::zero()
                                       : std::chrono::nanoseconds(static_cast<std::int64_t>(boundNs - waitedNs));
            return std::max(remaining, std::chrono::nanoseconds(metalStarvedDrawableGrace));
        }

        [[nodiscard]] Error metalAcquireExpiry(const detail::AcquireDeadline& deadline, std::string message)
        {
            auto error = metalSelectionError(ErrorCode::notReady, std::move(message));
            return deadline.expiry(std::move(error));
        }

        [[nodiscard]] Error metalVisibilityUnconfirmedError()
        {
            return metalSelectionError(
                ErrorCode::notReady,
                "CAMetalLayer has not returned a drawable and the main thread has not refreshed the NSView "
                "visibility, so the surface may be hidden; acquire returned instead of waiting further while "
                "the drawable request continues.");
        }

    } // namespace

    Result<AcquiredSwapchainImage> MetalDevice::acquireNextImage(SwapchainHandle swapchain,
                                                                 std::optional<std::chrono::nanoseconds> timeout)
    {
        const MetalAutoreleasePool autoreleasePool;
        if (auto blocked = requireActive(); !blocked)
        {
            return std::unexpected(std::move(blocked.error()));
        }
        const detail::AcquireDeadline deadline(timeout, std::chrono::seconds(1));

        const auto operation = lockMetalSwapchainOperations(mutex_, native_, swapchain, deadline);
        if (!operation)
        {
            return std::unexpected(deadline.lockTimeout());
        }
        auto lock = deadline.lock(mutex_);
        if (!lock.owns_lock())
        {
            return std::unexpected(deadline.lockTimeout());
        }
        auto ready = validateMetalSwapchainAcquirable(native_, swapchain);
        if (!ready)
        {
            return std::unexpected(std::move(ready.error()));
        }
#ifdef RACHIS_TESTING
        if (auto injected = consumeInjectedMetalDrawableFailure(); !injected)
        {
            return std::unexpected(deadline.expiry(std::move(injected.error())));
        }
#endif
        const auto record = ready->first;
        std::uint64_t poolFreedNs = 0;
        if (record->inFlightPresents >= metalDrawableCount(record->desc) && !record->inFlight.empty())
        {
            const auto backend = native_;
            const auto oldestValue = record->inFlight.front().timelineValue;
            lock.unlock();
            auto& timeline = backend->timelines[metalQueueIndex(QueueType::graphics)];
            auto waited = deadline.timed() && !deadline.unbounded()
                              ? waitForMetalValueStrictly(*backend, timeline, oldestValue, deadline)
                              : waitForMetalValue(*backend, timeline, oldestValue, deadline.remainingMs());
            if (!waited)
            {
                return std::unexpected(std::move(waited.error()));
            }
            if (auto blocked = requireActive(); !blocked)
            {
                return std::unexpected(std::move(blocked.error()));
            }
            if (!deadline.relock(lock))
            {
                return std::unexpected(deadline.lockTimeout());
            }
            ready = validateMetalSwapchainAcquirable(native_, swapchain);
            if (!ready)
            {
                return std::unexpected(std::move(ready.error()));
            }
            if (record->inFlightPresents >= metalDrawableCount(record->desc))
            {
                return std::unexpected(metalAcquireExpiry(
                    deadline, "The CAMetalLayer drawable pool is exhausted until a present retires."));
            }
            poolFreedNs = metalNowNs();
        }

        for (;;)
        {
            const bool reusedFetch = record->drawableFetch != nullptr;
            if (!reusedFetch)
            {
                record->drawableFetch = startMetalDrawableFetch(ready->second);
            }
            const auto fetch = record->drawableFetch;
            std::shared_ptr<MetalViewVisibility> visibility;
            if (const auto* surface = native_->surfaces.find(record->surface);
                surface != nullptr && *surface != nullptr)
            {
                visibility = (*surface)->viewVisibility;
            }
            const auto starvationWait = deadline.timed()
                                            ? std::chrono::nanoseconds::zero()
                                            : metalDrawableStarvationWait(*fetch, visibility.get(), poolFreedNs);
            lock.unlock();
            const auto waitOutcome =
                deadline.timed() ? waitForMetalDrawableFetch(fetch, deadline, visibility)
                                 : waitForMetalDrawableFetch(
                                       fetch, detail::AcquireDeadline(starvationWait, starvationWait), visibility);
            auto active = requireActive();
            if (!deadline.relock(lock))
            {
                return std::unexpected(deadline.lockTimeout());
            }
            if (!active)
            {
                return std::unexpected(std::move(active.error()));
            }
            if (auto current = validateMetalDrawableWaitOutcome(native_, *record, swapchain); !current)
            {
                return std::unexpected(std::move(current.error()));
            }
            if (waitOutcome != MetalDrawableWaitOutcome::arrived)
            {
                ready = validateMetalSwapchainAcquirable(native_, swapchain);
                if (!ready)
                {
                    return std::unexpected(std::move(ready.error()));
                }
                if (waitOutcome == MetalDrawableWaitOutcome::hidden && !deadline.expired())
                {
                    continue;
                }
                if (waitOutcome == MetalDrawableWaitOutcome::visibilityUnconfirmed)
                {
                    return std::unexpected(metalVisibilityUnconfirmedError());
                }
                if (!deadline.timed())
                {
                    return std::unexpected(metalSelectionError(
                        ErrorCode::notReady,
                        "CAMetalLayer has not returned a drawable within the starvation bound (the window may be "
                        "covered); acquire returned without waiting further while the drawable request continues."));
                }
                return std::unexpected(
                    metalAcquireExpiry(deadline, "CAMetalLayer did not return a drawable within the acquire timeout."));
            }
            id<CAMetalDrawable> drawable = nil;
            {
                std::scoped_lock const fetchLock(fetch->mutex);
                drawable = fetch->drawable;
                fetch->drawable = nil;
            }
            record->drawableFetch = nullptr;
            @autoreleasepool
            {
                if (drawable != nil && metalDrawableFits(drawable, *record))
                {
                    return publishAcquiredDrawable(*native_, *record, swapchain, drawable);
                }
                drawable = nil;
            }
            if ((!reusedFetch && !deadline.timed()) || deadline.expired())
            {
                return std::unexpected(
                    metalAcquireExpiry(deadline, "CAMetalLayer nextDrawable timed out or returned nil."));
            }
            if (deadline.unbounded() && visibility != nullptr && ![NSThread isMainThread])
            {
                if (metalVisibilityRefreshStalled(*visibility))
                {
                    return std::unexpected(metalVisibilityUnconfirmedError());
                }
                pollMetalViewVisibility(visibility);
            }
            ready = validateMetalSwapchainAcquirable(native_, swapchain);
            if (!ready)
            {
                return std::unexpected(std::move(ready.error()));
            }
            if (deadline.unbounded())
            {
                lock.unlock();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                active = requireActive();
                if (!deadline.relock(lock))
                {
                    return std::unexpected(deadline.lockTimeout());
                }
                if (!active)
                {
                    return std::unexpected(std::move(active.error()));
                }
                if (auto current = validateMetalDrawableWaitOutcome(native_, *record, swapchain); !current)
                {
                    return std::unexpected(std::move(current.error()));
                }
                ready = validateMetalSwapchainAcquirable(native_, swapchain);
                if (!ready)
                {
                    return std::unexpected(std::move(ready.error()));
                }
                if (visibility != nullptr && ![NSThread isMainThread] && metalVisibilityRefreshStalled(*visibility))
                {
                    return std::unexpected(metalVisibilityUnconfirmedError());
                }
            }
        }
    }

    bool MetalDevice::hasAcquiredSwapchainImage(SwapchainHandle swapchain) const noexcept
    {
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return false;
        }
        const auto* found = native_->swapchains.find(swapchain);
        return found != nullptr && *found != nullptr && (*found)->acquired && (*found)->drawable != nil;
    }

    Status MetalDevice::cancelSwapchainImage(SwapchainHandle swapchain)
    {
        const MetalAutoreleasePool autoreleasePool;
        const auto operation = lockMetalSwapchainOperations(mutex_, native_, swapchain);
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidState, "Metal cancelSwapchainImage requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        auto& record = **found;
        if (!record.acquired)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                       "Cancel requires one currently acquired swapchain image."));
        }
        dropAcquiredSwapchainLease(*native_, record);
        return {};
    }

    namespace
    {

        [[nodiscard]] bool metalRenderCompleteForeignOrUnsubmitted(const MetalDeviceNative& native,
                                                                   TimelinePoint renderComplete)
        {
            return renderComplete.isValid() &&
                   (!isValidMetalQueueType(renderComplete.queueType()) ||
                    detail::TimelinePointAccess::deviceToken(renderComplete) != native.deviceToken ||
                    renderComplete.value() >
                        native.timelines[metalQueueIndex(renderComplete.queueType())].lastSubmitted.load(
                            std::memory_order_acquire));
        }

        [[nodiscard]] Result<MetalSwapchainRecord*> findPresentableMetalSwapchain(MetalDeviceNative& native,
                                                                                  SwapchainHandle swapchain,
                                                                                  TimelinePoint renderComplete)
        {
            if (metalRenderCompleteForeignOrUnsubmitted(native, renderComplete))
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidArgument, "Presentation references a foreign or unsubmitted timeline point."));
            }
            auto* found = native.swapchains.find(swapchain);
            if (found == nullptr || *found == nullptr)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
            }
            auto& record = **found;
            if ((!record.acquired || record.drawable == nil) && !record.leaseDroppedByHostClose)
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::invalidState, "Presentation requires one currently acquired swapchain image."));
            }
            return &record;
        }

        [[nodiscard]] std::optional<PresentStatus> unpresentableSurfaceStatus(MetalDeviceNative& native,
                                                                              MetalSwapchainRecord& record)
        {
            if (record.leaseDroppedByHostClose)
            {
                record.leaseDroppedByHostClose = false;
                return PresentStatus::surfaceOutOfDate;
            }
            auto* surface = native.surfaces.find(record.surface);
            if (surface == nullptr || *surface == nullptr)
            {
                dropAcquiredSwapchainLease(native, record);
                return PresentStatus::surfaceOutOfDate;
            }
            if (metalSurfaceIsHidden(**surface))
            {
                dropAcquiredSwapchainLease(native, record);
                return PresentStatus::occluded;
            }
            const auto live = metalLayerBackingPixels((*surface)->layer);
            if (live.first != record.desc.width || live.second != record.desc.height)
            {
                dropAcquiredSwapchainLease(native, record);
                return PresentStatus::surfaceOutOfDate;
            }
            return std::nullopt;
        }

        [[nodiscard]] bool metalPresentTimelineExhausted(const MetalSwapchainRecord& record,
                                                         const MetalQueueTimeline& timeline)
        {
            return record.submittedPresentationSequence == std::numeric_limits<std::uint64_t>::max() ||
                   !hasUnreservedMetalTimelineSlot(timeline.nextValue) || timeline.event == nil;
        }

        [[nodiscard]] PresentStatus submitMetalDrawablePresent(MetalDeviceNative& native,
                                                               MetalSwapchainRecord& record,
                                                               MetalQueueTimeline& timeline,
                                                               TimelinePoint renderComplete)
        {
            @autoreleasepool
            {
                id<CAMetalDrawable> const drawable = record.drawable;
                const auto submittedValue = timeline.nextValue;
                record.inFlight.push_back(MetalInFlightPresent{
                    .imageIndex = record.acquiredImageIndex, .timelineValue = submittedValue, .drawable = drawable});
                if (renderComplete.isValid())
                {
                    auto& waited = native.timelines[metalQueueIndex(renderComplete.queueType())];
                    [native.commandQueue waitForEvent:waited.event value:renderComplete.value()];
                }
                const void* const drawableToken = (__bridge const void*)drawable;
                const bool alreadyWaited = record.waitedDrawableToken.load(std::memory_order_acquire) == drawableToken;
                dropAcquiredSwapchainLease(native, record);
                if (!alreadyWaited)
                {
                    [native.commandQueue waitForDrawable:drawable];
                }
                const auto presentationSequence = record.submittedPresentationSequence + 1;
                const auto feedback = record.presentationFeedback;
                std::shared_ptr<MetalViewVisibility> visibility;
                if (const auto* surface = native.surfaces.find(record.surface);
                    surface != nullptr && *surface != nullptr)
                {
                    visibility = (*surface)->viewVisibility;
                }
                feedback->submitted(presentationSequence);
                [drawable addPresentedHandler:^(id<MTLDrawable> presentedDrawable) {
                  @autoreleasepool
                  {
                      const bool visible =
                          visibility == nullptr || visibility->onScreen.load(std::memory_order_acquire);
                      feedback->presented(presentationSequence, presentedDrawable.presentedTime, visible);
                  }
                }];
                [native.commandQueue signalDrawable:drawable];
                [drawable present];
                record.submittedPresentationSequence = presentationSequence;
                [native.commandQueue signalEvent:timeline.event value:submittedValue];
                ++timeline.nextValue;
                timeline.lastSubmitted.store(submittedValue, std::memory_order_release);
                record.inFlightPresents = static_cast<std::uint32_t>(record.inFlight.size());
                const auto now = metalNowNs();
                if (record.lastPresentSubmitNs != 0)
                {
                    record.lastPresentIntervalNs = now - record.lastPresentSubmitNs;
                }
                record.lastPresentSubmitNs = now;
                return PresentStatus::presented;
            }
        }

    } // namespace

    Result<PresentStatus> MetalDevice::present(SwapchainHandle swapchain, TimelinePoint renderComplete)
    {
        const MetalAutoreleasePool autoreleasePool;
        if (auto blocked = requireActive(); !blocked)
        {
            return std::unexpected(std::move(blocked.error()));
        }
#ifdef RACHIS_TESTING
        if (auto injected = consumeInjectedMetalPresentLoss(*this); !injected)
        {
            return std::unexpected(std::move(injected.error()));
        }
        const auto injectedPresentFailure = rachis::metal::test::nextInjectedPresentFailure().exchange(
            rachis::metal::test::InjectedPresentFailure::none, std::memory_order_relaxed);
#endif

        const auto operation = lockMetalSwapchainOperations(mutex_, native_, swapchain);
        {
            std::scoped_lock const lock(mutex_);
            if (native_ == nullptr || native_->device == nil || native_->commandQueue == nil ||
                native_->queueGate == nullptr)
            {
                return std::unexpected(
                    metalSelectionError(ErrorCode::invalidState, "Metal present requires an active device."));
            }
            auto found = findPresentableMetalSwapchain(*native_, swapchain, renderComplete);
            if (!found)
            {
                return std::unexpected(std::move(found.error()));
            }
            auto& record = **found;
#ifdef RACHIS_TESTING
            if (injectedPresentFailure == rachis::metal::test::InjectedPresentFailure::beforeConsumeValidationError)
            {
                return std::unexpected(metalSelectionError(ErrorCode::validationError,
                                                           "Injected pre-consume Metal present validation failure."));
            }
#endif
            if (auto unpresentable = unpresentableSurfaceStatus(*native_, record); unpresentable.has_value())
            {
                return *unpresentable;
            }

            const std::scoped_lock gateLock(native_->queueGate->mutex);
            auto& timeline = native_->timelines[metalQueueIndex(QueueType::graphics)];
            if (metalPresentTimelineExhausted(record, timeline))
            {
                return std::unexpected(metalSelectionError(
                    ErrorCode::resourceExhausted, "The queue timeline is exhausted and cannot be reused safely."));
            }
#ifdef RACHIS_TESTING
            if (injectedPresentFailure == rachis::metal::test::InjectedPresentFailure::afterConsumeNativeFailure)
            {
                dropAcquiredSwapchainLease(*native_, record);
                return std::unexpected(
                    metalSelectionError(ErrorCode::nativeFailure, "Injected post-consume Metal present failure."));
            }
            if (injectedPresentFailure == rachis::metal::test::InjectedPresentFailure::afterConsumeDeviceLost)
            {
                dropAcquiredSwapchainLease(*native_, record);
            }
            else
#endif
            {
                const auto status = submitMetalDrawablePresent(*native_, record, timeline, renderComplete);
                auto* surface = native_->surfaces.find(record.surface);
                const auto visibility =
                    surface != nullptr && *surface != nullptr ? (*surface)->viewVisibility : nullptr;
                if (visibility != nullptr)
                {
                    visibility->presented.store(true, std::memory_order_release);
                }
                if (surface != nullptr && *surface != nullptr && record.drawableFetch == nullptr &&
                    (*surface)->layer != nil && (visibility == nullptr || !visibility->hidden()))
                {
                    record.drawableFetch = startMetalDrawableFetch((*surface)->layer);
                }
                return status;
            }
        }
#ifdef RACHIS_TESTING
        return std::unexpected(injectDeviceLoss().error());
#endif
    }

    Result<SwapchainPresentationInfo> MetalDevice::querySwapchainPresentation(SwapchainHandle swapchain) const
    {
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                       "Metal querySwapchainPresentation requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        const auto& record = **found;
        return SwapchainPresentationInfo{
            .format = record.desc.format,
            .colorSpace = record.desc.colorSpace,
            .presentMode = record.desc.presentMode,
            .usage = record.desc.usage,
            .imageCount = metalDrawableCount(record.desc),
            .framesInFlightBound = metalDrawableCount(record.desc),
            .width = record.desc.width,
            .height = record.desc.height,
            .hdr = false,
        };
    }

    Result<SwapchainFrameTiming> MetalDevice::querySwapchainFrameTiming(SwapchainHandle swapchain) const
    {
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(metalSelectionError(ErrorCode::invalidState,
                                                       "Metal querySwapchainFrameTiming requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        const auto& record = **found;
        const auto* surface = native_->surfaces.find(record.surface);
        const bool hidden = surface != nullptr && *surface != nullptr && metalSurfaceIsHidden(**surface);
        return SwapchainFrameTiming{
            .lastAcquireNs = record.lastAcquireNs,
            .lastPresentSubmitNs = record.lastPresentSubmitNs,
            .lastPresentIntervalNs = record.lastPresentIntervalNs,
            .presentsCompleted = record.presentsCompleted,
            .inFlightPresents = record.inFlightPresents,
            .hidden = hidden || record.desc.width == 0 || record.desc.height == 0,
            .presentationSupported = true,
            .presentationGeneration = record.generation,
            .submittedPresentationSequence = record.submittedPresentationSequence,
            .displayedPresentationSequence = record.presentationFeedback->displayedSequence(),
        };
    }

    Result<SwapchainPresentTimings> MetalDevice::querySwapchainPresentTimings(
        SwapchainHandle swapchain, std::uint64_t firstSequence, const detail::PresentTimingSink& records) const
    {
        std::scoped_lock const lock(mutex_);
        if (native_ == nullptr)
        {
            return std::unexpected(metalSelectionError(
                ErrorCode::invalidState, "Metal querySwapchainPresentTimings requires an active device."));
        }
        auto* found = native_->swapchains.find(swapchain);
        if (found == nullptr || *found == nullptr)
        {
            return std::unexpected(
                metalSelectionError(ErrorCode::invalidArgument, "The swapchain handle is invalid or stale."));
        }
        const auto& record = **found;
        SwapchainPresentTimings timings{
            .cpuClock = CpuClock::machAbsoluteTime,
            .cpuFrequency = record.presentationFeedback->ticksPerSecond(),
            .generation = record.generation,
        };
        if (const auto* surface = native_->surfaces.find(record.surface);
            surface != nullptr && *surface != nullptr && (*surface)->viewVisibility != nullptr)
        {
            const auto& visibility = *(*surface)->viewVisibility;
            pollMetalViewVisibility((*surface)->viewVisibility);
            timings.refreshIntervalNs = visibility.minRefreshIntervalNs.load(std::memory_order_acquire);
            timings.maxRefreshIntervalNs = visibility.maxRefreshIntervalNs.load(std::memory_order_acquire);
            if (timings.refreshIntervalNs == 0 || timings.maxRefreshIntervalNs < timings.refreshIntervalNs)
            {
                timings.refreshIntervalNs = 0;
                timings.maxRefreshIntervalNs = 0;
            }
        }
        const auto snapshot = record.presentationFeedback->readTimings(firstSequence, records);
        timings.submittedSequence = snapshot.submittedSequence;
        timings.settledSequence = snapshot.settledSequence;
        timings.firstAvailableSequence = snapshot.firstAvailableSequence;
        timings.recordCount = snapshot.recordCount;
        return timings;
    }

} // namespace rachis::metal

namespace rachis::metal
{

    MetalViewVisibility::~MetalViewVisibility()
    {
        detachMetalViewVisibility(*this);
    }

} // namespace rachis::metal

@implementation RachisMetalWindowObserver
{
    std::weak_ptr<rachis::metal::MetalViewVisibility> _visibility;
}

- (instancetype)initWithVisibility:(std::weak_ptr<rachis::metal::MetalViewVisibility>)visibility
{
    self = [super init];
    if (self != nil)
    {
        _visibility = std::move(visibility);
    }
    return self;
}

- (void)windowStateChanged:(NSNotification*)notification
{
    rachis::metal::handleMetalWindowNotification(_visibility.lock(), notification);
}

@end
