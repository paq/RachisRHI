#include "Metal/MetalTestHooks.h"
#include "MetalSurfaceTestHost.h"
#include "Rachis/Device.h"
#include "RhiTestSupport.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

namespace
{

    [[nodiscard]] rachis::DeviceDesc metalDesc() noexcept
    {
        return rachis::DeviceDesc{
            .backend = rachis::Backend::metal,
            .validation = rachis::ValidationLevel::standard,
            .requireValidation = false,
            .enableDred = false,
        };
    }

    struct WorkerFrame final
    {
        std::optional<rachis::ErrorCode> acquireError;
        bool acquired = false;
        bool presented = false;
    };

    [[nodiscard]] bool recordClearFrame(rachis::Device& device,
                                        rachis::CommandBuffer& command,
                                        const rachis::AcquiredSwapchainImage& image)
    {
        if (!device
                 .textureBarrier(command,
                                 {
                                     .texture = image.texture,
                                     .stagesBefore = image.initialStages,
                                     .stagesAfter = rachis::PipelineStage::renderTarget,
                                     .accessBefore = image.initialAccess,
                                     .accessAfter = rachis::Access::renderTarget,
                                     .layoutBefore = image.initialLayout,
                                     .layoutAfter = rachis::TextureLayout::renderTarget,
                                 })
                 .has_value())
        {
            return false;
        }
        const std::array attachments{
            rachis::ColorAttachment{
                .view = image.renderTargetView,
                .loadOperation = rachis::LoadOperation::clear,
                .storeOperation = rachis::StoreOperation::store,
                .clearValue = {0.25F, 0.5F, 0.75F, 1.0F},
            },
        };
        if (!device.beginRendering(command, {.colorAttachments = attachments}).has_value() ||
            !device.endRendering(command).has_value())
        {
            return false;
        }
        return device
            .textureBarrier(command,
                            {
                                .texture = image.texture,
                                .stagesBefore = rachis::PipelineStage::renderTarget,
                                .stagesAfter = image.requiredFinalStages,
                                .accessBefore = rachis::Access::renderTarget,
                                .accessAfter = image.requiredFinalAccess,
                                .layoutBefore = rachis::TextureLayout::renderTarget,
                                .layoutAfter = image.requiredFinalLayout,
                            })
            .has_value();
    }

    [[nodiscard]] WorkerFrame presentFrameOnWorker(rachis::Device& device, rachis::SwapchainHandle swapchain)
    {
        WorkerFrame frame;
        std::thread worker([&]() {
            auto image = device.acquireNextImage(swapchain);
            if (!image)
            {
                frame.acquireError = image.error().code;
                return;
            }
            frame.acquired = true;
            auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
            if (!command || !recordClearFrame(device, *command, *image))
            {
                static_cast<void>(device.cancelSwapchainImage(swapchain));
                return;
            }
            auto submitted = device.submit(std::move(*command));
            if (!submitted)
            {
                static_cast<void>(device.cancelSwapchainImage(swapchain));
                return;
            }
            auto presented = device.present(swapchain, *submitted);
            frame.presented = presented.has_value() && *presented == rachis::PresentStatus::presented;
        });
        worker.join();
        return frame;
    }

} // namespace

TEST_CASE("Metal surfaces require a host-owned CAMetalLayer and reject foreign kinds",
          "[size:large][rhi][metal][surface][validation]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    auto win32 = device.createSurface({.kind = rachis::SurfaceKind::win32, .windowHandle = &device});
    REQUIRE_FALSE(win32);
    CHECK(win32.error().code == rachis::ErrorCode::unsupported);

    auto missing = device.createSurface({.kind = rachis::SurfaceKind::caMetalLayer});
    REQUIRE_FALSE(missing);
    CHECK(missing.error().code == rachis::ErrorCode::invalidArgument);

    void* const notLayer = rxMetalTestCreateNonLayerObject();
    auto wrongType = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = notLayer,
        .label = "not a layer",
    });
    rxMetalTestRelease(notLayer);
    REQUIRE_FALSE(wrongType);
    CHECK(wrongType.error().code == rachis::ErrorCode::invalidArgument);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const notView = rxMetalTestCreateNonLayerObject();
    auto wrongView = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = notView,
        .label = "bad view",
    });
    rxMetalTestRelease(notView);
    rxMetalTestRelease(layer);
    REQUIRE_FALSE(wrongView);
    CHECK(wrongView.error().code == rachis::ErrorCode::invalidArgument);
}

TEST_CASE("Metal surfaces reject a CAMetalLayer bound to a different device",
          "[size:large][rhi][metal][surface][validation]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const nativeDevice = rachis::metal::boundNativeMetalDeviceHandle();
    REQUIRE(nativeDevice != nullptr);
    void* const foreign = rxMetalTestCreateLayerOnOtherDevice(nativeDevice, 32, 24);
    if (foreign == nullptr)
    {
        SKIP("Host exposes a single Metal device");
    }
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = foreign,
        .label = "foreign device layer",
    });
    rxMetalTestRelease(foreign);
    REQUIRE_FALSE(surface);
    CHECK(surface.error().code == rachis::ErrorCode::invalidArgument);
}

TEST_CASE("Metal CAMetalLayer surfaces publish drawable size and survive host detach",
          "[size:large][rhi][metal][surface][gpu]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(128, 96);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "Metal host layer",
    });
    REQUIRE(surface);
    auto caps = device.querySurfaceCapabilities(*surface);
    REQUIRE(caps);
    CHECK(caps->preferredWidth == 128);
    CHECK(caps->preferredHeight == 96);
    CHECK(rachis::hasAny(caps->usages, rachis::TextureUsage::renderTarget));
    CHECK(rachis::supportsPresentMode(caps->presentModes, rachis::PresentMode::fifo));
    CHECK(rachis::supportsPresentMode(caps->presentModes, rachis::PresentMode::immediate));
    REQUIRE_FALSE(caps->formats.empty());

    rxMetalTestSetDrawableSize(layer, 256, 144);
    auto resized = device.querySurfaceCapabilities(*surface);
    REQUIRE(resized);
    CHECK(resized->preferredWidth == 256);
    CHECK(resized->preferredHeight == 144);

    REQUIRE(device.destroySurface(*surface).has_value());
    auto stale = device.querySurfaceCapabilities(*surface);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().code == rachis::ErrorCode::invalidArgument);

    auto replacement = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "Metal replacement layer",
    });
    REQUIRE(replacement);
    REQUIRE(device.destroySurface(*replacement).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal surfaces accept a host-owned layer without a view", "[size:large][rhi][metal][surface][gpu]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .label = "layer only",
    });
    REQUIRE(surface);
    auto caps = device.querySurfaceCapabilities(*surface);
    REQUIRE(caps);
    CHECK(caps->preferredWidth == 64);
    CHECK(caps->preferredHeight == 48);
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(layer);
}

TEST_CASE("Metal surfaces accept host close from another thread while queries run",
          "[size:large][rhi][metal][surface][gpu]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(96, 64);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "close race",
    });
    REQUIRE(surface);

    std::atomic<bool> closed{false};
    std::atomic<bool> closeSucceeded{false};
    std::thread closer([&]() {
        const auto closedSurface = rachis::metal::notifySurfaceHostClose(*surface);
        closeSucceeded.store(closedSurface.has_value(), std::memory_order_release);
        closed.store(true, std::memory_order_release);
    });
    while (!closed.load(std::memory_order_acquire))
    {
        auto caps = device.querySurfaceCapabilities(*surface);
        if (!caps)
        {
            CHECK((caps.error().code == rachis::ErrorCode::invalidArgument ||
                   caps.error().code == rachis::ErrorCode::notReady));
        }
    }
    closer.join();
    CHECK(closeSucceeded.load(std::memory_order_acquire));
    auto stale = device.querySurfaceCapabilities(*surface);
    REQUIRE_FALSE(stale);
    CHECK(stale.error().code == rachis::ErrorCode::invalidArgument);
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
}

TEST_CASE("Metal surface test host runs worker-thread calls on the main thread and starts AppKit there",
          "[size:large][rhi][metal][surface][concurrency]")
{
    std::atomic<bool> finished{false};
    void* layer = nullptr;
    void* view = nullptr;
    std::thread worker([&] {
        layer = rxMetalTestCreateLayer(32, 24);
        view = layer == nullptr ? nullptr : rxMetalTestCreateView(layer);
        finished.store(true, std::memory_order_release);
    });
    while (!finished.load(std::memory_order_acquire))
    {
        rxMetalTestPumpMainRunLoop(0.01);
    }
    worker.join();
    CHECK(rxMetalTestAppKitStartedOnMainThread());
    CHECK(layer != nullptr);
    CHECK(view != nullptr);
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
}

TEST_CASE("Metal surface test host skips a worker-thread call instead of deadlocking while the main thread is blocked",
          "[size:large][rhi][metal][surface][concurrency]")
{
    std::promise<void*> blockedCall;
    auto blockedResult = blockedCall.get_future();
    std::thread blockedWorker([&blockedCall] { blockedCall.set_value(rxMetalTestCreateLayer(32, 24)); });
    const bool returnedWhileBlocked = blockedResult.wait_for(std::chrono::seconds(15)) == std::future_status::ready;
    CHECK(returnedWhileBlocked);
    while (blockedResult.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    {
        rxMetalTestPumpMainRunLoop(0.01);
    }
    blockedWorker.join();
    void* const skipped = blockedResult.get();
    CHECK(skipped == nullptr);
    rxMetalTestRelease(skipped);

    std::atomic<bool> finished{false};
    void* layer = nullptr;
    std::thread worker([&] {
        layer = rxMetalTestCreateLayer(32, 24);
        finished.store(true, std::memory_order_release);
    });
    while (!finished.load(std::memory_order_acquire))
    {
        rxMetalTestPumpMainRunLoop(0.01);
    }
    worker.join();
    CHECK(rxMetalTestAppKitStartedOnMainThread());
    CHECK(layer != nullptr);
    rxMetalTestRelease(layer);
}

TEST_CASE("Metal acquire and present on a worker thread read the host NSView only on the main thread",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateProbeView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "worker presentation",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "worker drawable",
    });
    REQUIRE(swapchain);

    const auto visible = presentFrameOnWorker(device, *swapchain);
    CHECK(visible.acquired);
    CHECK(visible.presented);

    rxMetalTestSetViewHidden(view, true);
    rxMetalTestDrainMainQueue();
    const auto hidden = presentFrameOnWorker(device, *swapchain);
    CHECK_FALSE(hidden.acquired);
    REQUIRE(hidden.acquireError.has_value());
    CHECK(*hidden.acquireError == rachis::ErrorCode::notReady);

    rxMetalTestSetViewHidden(view, false);
    rxMetalTestDrainMainQueue();
    const auto shown = presentFrameOnWorker(device, *swapchain);
    CHECK(shown.acquired);
    CHECK(shown.presented);

    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);
    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal present-timing queries and acquires read cached view visibility without posting to the main queue",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateProbeView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "steady-state visibility",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::immediate,
        .label = "steady-state drawable",
    });
    REQUIRE(swapchain);
    rxMetalTestDrainMainQueue();

    constexpr int iterations = 500;
    const auto postsBefore = rachis::metal::test::viewVisibilityMainQueuePosts().load();
    std::atomic<bool> finished{false};
    int timingsRead = 0;
    int acquired = 0;
    std::chrono::steady_clock::duration elapsed{};
    std::thread worker([&] {
        std::array<rachis::PresentTiming, 4> records{};
        const auto started = std::chrono::steady_clock::now();
        for (int index = 0; index < iterations; ++index)
        {
            if (device.querySwapchainPresentTimings(*swapchain, 0, records))
            {
                ++timingsRead;
            }
            if (auto image = device.acquireNextImage(*swapchain))
            {
                ++acquired;
                static_cast<void>(device.cancelSwapchainImage(*swapchain));
            }
        }
        elapsed = std::chrono::steady_clock::now() - started;
        finished.store(true, std::memory_order_release);
    });
    while (!finished.load(std::memory_order_acquire))
    {
        rxMetalTestPumpMainRunLoop(0.001);
    }
    worker.join();
    const auto posts = rachis::metal::test::viewVisibilityMainQueuePosts().load() - postsBefore;

    CHECK(timingsRead == iterations);
    CHECK(acquired == iterations);
    const auto backstopRefreshes = static_cast<std::uint64_t>(elapsed / std::chrono::milliseconds(250)) + 1;
    INFO("main-queue posts: " << posts << " over " << iterations << " frames in "
                              << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms");
    CHECK(posts <= backstopRefreshes);
    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestDrainMainQueue();
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal destroySurface leaves no queued main-queue work that touches the host view",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateProbeView(layer);
    rxMetalTestDrainMainQueue();
    const auto createOffMain = [&] {
        std::optional<rachis::SurfaceHandle> surface;
        std::thread worker([&] {
            auto made = device.createSurface({
                .kind = rachis::SurfaceKind::caMetalLayer,
                .windowHandle = layer,
                .displayHandle = view,
                .label = "teardown surface",
            });
            if (made)
            {
                surface = *made;
            }
        });
        worker.join();
        return surface;
    };

    SECTION("destroyed on a worker before the main thread runs the posted refresh")
    {
        std::optional<rachis::SurfaceHandle> surface;
        bool destroyed = false;
        std::thread worker([&] {
            auto made = device.createSurface({
                .kind = rachis::SurfaceKind::caMetalLayer,
                .windowHandle = layer,
                .displayHandle = view,
                .label = "teardown surface",
            });
            if (made)
            {
                surface = *made;
                destroyed = device.destroySurface(*made).has_value();
            }
        });
        worker.join();
        REQUIRE(surface.has_value());
        CHECK(destroyed);
    }

    SECTION("destroyed on the main thread before it runs the posted refresh")
    {
        const auto surface = createOffMain();
        REQUIRE(surface.has_value());
        CHECK(device.destroySurface(*surface).has_value());
    }

    SECTION("created on the main thread and destroyed on a worker after observation is installed")
    {
        auto surface = device.createSurface({
            .kind = rachis::SurfaceKind::caMetalLayer,
            .windowHandle = layer,
            .displayHandle = view,
            .label = "installed teardown surface",
        });
        REQUIRE(surface);
        REQUIRE(rxMetalTestDrainMainQueue());
        bool destroyed = false;
        std::thread worker([&] { destroyed = device.destroySurface(*surface).has_value(); });
        worker.join();
        CHECK(destroyed);
    }

    const auto accessesAtDestroy = rxMetalTestProbeViewAccesses();
    REQUIRE(rxMetalTestDrainMainQueue());
    CHECK(rxMetalTestProbeViewAccesses() == accessesAtDestroy);
    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);

    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    REQUIRE(rxMetalTestDrainMainQueue());
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal visibility read coalesces a reentrant synchronous window notification without deadlocking",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateProbeView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "reentrant notification surface",
    });
    REQUIRE(surface);
    REQUIRE(rxMetalTestDrainMainQueue());

    rxMetalTestArmProbeViewWindowNotification(true);
    const auto accessesBefore = rxMetalTestProbeViewAccesses();
    auto caps = device.querySurfaceCapabilities(*surface);
    REQUIRE(caps);
    CHECK(rxMetalTestProbeViewAccesses() > accessesBefore + 2);
    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);

    bool destroyed = false;
    std::thread worker([&] { destroyed = device.destroySurface(*surface).has_value(); });
    worker.join();
    CHECK(destroyed);
    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);

    rxMetalTestArmProbeViewWindowNotification(false);
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    REQUIRE(rxMetalTestDrainMainQueue());
    CHECK(device.diagnosticCounts().errors == 0);
}

namespace
{

    struct InjectedOcclusion final
    {
        InjectedOcclusion() noexcept = default;

        ~InjectedOcclusion()
        {
            set(false);
        }

        InjectedOcclusion(const InjectedOcclusion&) = delete;
        InjectedOcclusion& operator=(const InjectedOcclusion&) = delete;
        InjectedOcclusion(InjectedOcclusion&&) = delete;
        InjectedOcclusion& operator=(InjectedOcclusion&&) = delete;

        static void set(bool occluded)
        {
            rachis::metal::test::injectedWindowOccluded().store(occluded, std::memory_order_release);
            rxMetalTestPostWindowOcclusionChange();
        }
    };

    struct InjectedMiniaturize final
    {
        InjectedMiniaturize() noexcept = default;

        ~InjectedMiniaturize()
        {
            rachis::metal::test::injectedWindowMiniaturized().store(false, std::memory_order_release);
            rachis::metal::test::injectedWindowOccluded().store(false, std::memory_order_release);
            rxMetalTestPostWindowOcclusionChange();
        }

        InjectedMiniaturize(const InjectedMiniaturize&) = delete;
        InjectedMiniaturize& operator=(const InjectedMiniaturize&) = delete;
        InjectedMiniaturize(InjectedMiniaturize&&) = delete;
        InjectedMiniaturize& operator=(InjectedMiniaturize&&) = delete;

        static void minimize()
        {
            rachis::metal::test::injectedWindowMiniaturized().store(true, std::memory_order_release);
            rachis::metal::test::injectedWindowOccluded().store(true, std::memory_order_release);
            rxMetalTestPostWindowMiniaturize();
        }

        static void restoreSilently()
        {
            rachis::metal::test::injectedWindowMiniaturized().store(false, std::memory_order_release);
            rachis::metal::test::injectedWindowOccluded().store(false, std::memory_order_release);
        }
    };

    struct DrawableGateRelease final
    {
        std::shared_ptr<rachis::metal::MetalCommitFeedbackGate> gate =
            std::make_shared<rachis::metal::MetalCommitFeedbackGate>();

        DrawableGateRelease()
        {
            rachis::metal::holdNextDrawableAcquire(gate);
        }

        ~DrawableGateRelease()
        {
            gate->release();
            rachis::metal::holdNextDrawableAcquire(nullptr);
        }

        DrawableGateRelease(const DrawableGateRelease&) = delete;
        DrawableGateRelease& operator=(const DrawableGateRelease&) = delete;
        DrawableGateRelease(DrawableGateRelease&&) = delete;
        DrawableGateRelease& operator=(DrawableGateRelease&&) = delete;
    };

    struct InjectedNilNextDrawable final
    {
        InjectedNilNextDrawable() noexcept
        {
            rachis::metal::test::injectedNilNextDrawable().store(true, std::memory_order_release);
        }

        ~InjectedNilNextDrawable()
        {
            rachis::metal::test::injectedNilNextDrawable().store(false, std::memory_order_release);
        }

        InjectedNilNextDrawable(const InjectedNilNextDrawable&) = delete;
        InjectedNilNextDrawable& operator=(const InjectedNilNextDrawable&) = delete;
        InjectedNilNextDrawable(InjectedNilNextDrawable&&) = delete;
        InjectedNilNextDrawable& operator=(InjectedNilNextDrawable&&) = delete;
    };

    struct TimedAcquire final
    {
        std::optional<rachis::ErrorCode> error;
        std::chrono::steady_clock::duration elapsed{};
    };

    [[nodiscard]] TimedAcquire acquireAndCancel(rachis::Device& device,
                                                rachis::SwapchainHandle swapchain,
                                                std::optional<std::chrono::nanoseconds> timeout = std::nullopt)
    {
        TimedAcquire result;
        const auto started = std::chrono::steady_clock::now();
        auto image =
            timeout.has_value() ? device.acquireNextImage(swapchain, *timeout) : device.acquireNextImage(swapchain);
        result.elapsed = std::chrono::steady_clock::now() - started;
        if (!image)
        {
            result.error = image.error().code;
            return result;
        }
        static_cast<void>(device.cancelSwapchainImage(swapchain));
        return result;
    }

    [[nodiscard]] std::optional<rachis::PresentStatus> presentAcquired(rachis::Device& device,
                                                                       rachis::SwapchainHandle swapchain,
                                                                       const rachis::AcquiredSwapchainImage& image)
    {
        auto command = rachis::test::acquireCommandBuffer(device, rachis::QueueType::graphics);
        if (!command || !recordClearFrame(device, *command, image))
        {
            return std::nullopt;
        }
        auto submitted = device.submit(std::move(*command));
        if (!submitted)
        {
            return std::nullopt;
        }
        auto presented = device.present(swapchain, *submitted);
        return presented ? std::optional{*presented} : std::nullopt;
    }

    constexpr auto occludedAcquireBound = std::chrono::milliseconds(100);

} // namespace

TEST_CASE("Metal window notification names match the AppKit constants", "[size:small][rhi][metal][surface]")
{
    CHECK(rxMetalTestWindowNotificationNamesMatch());
}

TEST_CASE("Metal acquire on a worker sees window occlusion from the notification without waiting on nextDrawable",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "occlusion surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "occlusion drawable",
    });
    REQUIRE(swapchain);
    const InjectedOcclusion occlusion;
    const auto first = presentFrameOnWorker(device, *swapchain);
    REQUIRE(first.presented);
    REQUIRE_FALSE(acquireAndCancel(device, *swapchain).error.has_value());

    SECTION("an occlusion change seen before the next acquire skips nextDrawable")
    {
        InjectedOcclusion::set(true);
        TimedAcquire covered;
        std::thread worker([&] { covered = acquireAndCancel(device, *swapchain); });
        worker.join();
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);
        CHECK(covered.elapsed < occludedAcquireBound);
        auto timing = device.querySwapchainFrameTiming(*swapchain);
        REQUIRE(timing);
        CHECK(timing->hidden);

        InjectedOcclusion::set(false);
        const auto shown = presentFrameOnWorker(device, *swapchain);
        CHECK(shown.acquired);
        CHECK(shown.presented);
    }

    SECTION("an occlusion change during a drawable wait ends the wait")
    {
        TimedAcquire covered;
        {
            const DrawableGateRelease release;
            std::thread worker([&] { covered = acquireAndCancel(device, *swapchain, std::chrono::seconds(2)); });
            REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));
            const auto occludedAt = std::chrono::steady_clock::now();
            InjectedOcclusion::set(true);
            worker.join();
            covered.elapsed = std::chrono::steady_clock::now() - occludedAt;
        }
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);
        CHECK(covered.elapsed < occludedAcquireBound);

        InjectedOcclusion::set(false);
        const auto shown = presentFrameOnWorker(device, *swapchain);
        CHECK(shown.acquired);
        CHECK(shown.presented);
    }

    SECTION("present reports occluded when the window is covered after acquire")
    {
        auto image = device.acquireNextImage(*swapchain);
        REQUIRE(image);
        InjectedOcclusion::set(true);
        const auto status = presentAcquired(device, *swapchain, *image);
        REQUIRE(status.has_value());
        CHECK(*status == rachis::PresentStatus::occluded);
        CHECK_FALSE(device.hasAcquiredSwapchainImage(*swapchain));

        InjectedOcclusion::set(false);
        auto again = device.acquireNextImage(*swapchain);
        REQUIRE(again);
        const auto shown = presentAcquired(device, *swapchain, *again);
        REQUIRE(shown.has_value());
        CHECK(*shown == rachis::PresentStatus::presented);
    }

    SECTION("resize while occluded recovers once the window is shown")
    {
        InjectedOcclusion::set(true);
        rxMetalTestSetDrawableSize(layer, 32, 24);
        REQUIRE(device.resizeSwapchain(*swapchain, 32, 24).has_value());
        const auto covered = acquireAndCancel(device, *swapchain);
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);

        InjectedOcclusion::set(false);
        auto image = device.acquireNextImage(*swapchain);
        REQUIRE(image);
        CHECK(image->width == 32);
        CHECK(image->height == 24);
        REQUIRE(device.cancelSwapchainImage(*swapchain).has_value());
    }

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal unbounded acquire returns notReady when a blocked main thread cannot refresh view visibility",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "blocked main surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "blocked main drawable",
    });
    REQUIRE(swapchain);
    const InjectedOcclusion occlusion;
    REQUIRE(presentFrameOnWorker(device, *swapchain).presented);
    REQUIRE_FALSE(acquireAndCancel(device, *swapchain).error.has_value());
    REQUIRE(rxMetalTestDrainMainQueue());

    SECTION("when nextDrawable stays blocked past the visibility refresh bound")
    {
        TimedAcquire stalled;
        {
            const DrawableGateRelease release;
            rachis::metal::test::injectedWindowOccluded().store(true, std::memory_order_release);
            auto pending = std::async(std::launch::async, [&] {
                return acquireAndCancel(device, *swapchain, std::chrono::nanoseconds::max());
            });
            REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));
            CHECK(pending.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
            const bool returned = pending.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            CHECK(returned);
            release.gate->release();
            stalled = pending.get();
        }
        REQUIRE(stalled.error.has_value());
        CHECK(*stalled.error == rachis::ErrorCode::notReady);
        CHECK(stalled.elapsed < std::chrono::seconds(2));
    }

    SECTION("when nextDrawable promptly returns nil while main stays blocked")
    {
        TimedAcquire stalled;
        {
            const InjectedNilNextDrawable nilDrawable;
            auto pending = std::async(std::launch::async, [&] {
                return acquireAndCancel(device, *swapchain, std::chrono::nanoseconds::max());
            });
            CHECK(pending.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout);
            const bool returned = pending.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            CHECK(returned);
            stalled = pending.get();
        }
        REQUIRE(stalled.error.has_value());
        CHECK(*stalled.error == rachis::ErrorCode::notReady);
        CHECK(stalled.elapsed < std::chrono::seconds(2));
    }

    SECTION("keeps waiting while a main-thread notification refreshes visibility before the bound")
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        std::thread poster([&] {
            std::array<rachis::PresentTiming, 4> records{};
            static_cast<void>(device.querySwapchainPresentTimings(*swapchain, 0, records));
        });
        poster.join();

        TimedAcquire acquired;
        {
            const DrawableGateRelease release;
            auto pending = std::async(std::launch::async, [&] {
                return acquireAndCancel(device, *swapchain, std::chrono::nanoseconds::max());
            });
            REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            InjectedOcclusion::set(false);
            CHECK(pending.wait_for(std::chrono::milliseconds(150)) == std::future_status::timeout);
            release.gate->release();
            acquired = pending.get();
        }
        CHECK_FALSE(acquired.error.has_value());
    }

    InjectedOcclusion::set(false);
    REQUIRE(rxMetalTestDrainMainQueue());
    const auto shown = presentFrameOnWorker(device, *swapchain);
    CHECK(shown.acquired);
    CHECK(shown.presented);

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal unbounded acquire on the main thread reads visibility itself instead of a queued refresh",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateProbeView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "main unbounded surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "main unbounded drawable",
    });
    REQUIRE(swapchain);
    REQUIRE(presentFrameOnWorker(device, *swapchain).presented);
    REQUIRE_FALSE(acquireAndCancel(device, *swapchain).error.has_value());
    REQUIRE(rxMetalTestDrainMainQueue());

    const auto postsBefore = rachis::metal::test::viewVisibilityMainQueuePosts().load();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::thread poster([&] {
        std::array<rachis::PresentTiming, 4> records{};
        static_cast<void>(device.querySwapchainPresentTimings(*swapchain, 0, records));
    });
    poster.join();
    REQUIRE(rachis::metal::test::viewVisibilityMainQueuePosts().load() > postsBefore);

    TimedAcquire waited;
    std::uint32_t accessesAtWaitStart = 0;
    std::uint32_t accessesBeforeRelease = 0;
    {
        const DrawableGateRelease release;
        std::thread releaser([&] {
            if (release.gate->waitForEntry(std::chrono::seconds(10)))
            {
                accessesAtWaitStart = rxMetalTestProbeViewAccesses();
                std::this_thread::sleep_for(std::chrono::milliseconds(800));
                accessesBeforeRelease = rxMetalTestProbeViewAccesses();
            }
            release.gate->release();
        });
        waited = acquireAndCancel(device, *swapchain, std::chrono::nanoseconds::max());
        releaser.join();
    }
    CHECK_FALSE(waited.error.has_value());
    CHECK(waited.elapsed >= std::chrono::milliseconds(700));
    CHECK(accessesBeforeRelease > accessesAtWaitStart);
    CHECK(rxMetalTestProbeViewOffMainAccesses() == 0);

    REQUIRE(rxMetalTestDrainMainQueue());
    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal releases a drawable that arrives after its request was abandoned",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .label = "abandoned fetch surface",
    });
    REQUIRE(surface);
    const rachis::SwapchainDesc swapchainDesc{
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::immediate,
        .label = "abandoned fetch drawable",
    };
    auto swapchain = device.createSwapchain(swapchainDesc);
    REQUIRE(swapchain);
    REQUIRE(presentFrameOnWorker(device, *swapchain).presented);
    REQUIRE_FALSE(acquireAndCancel(device, *swapchain).error.has_value());

    const auto waitForDiscards = [](std::uint64_t expected) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (rachis::metal::test::discardedOrphanDrawables().load() < expected &&
               std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };

    const auto discardedBefore = rachis::metal::test::discardedOrphanDrawables().load();
    SECTION("before arrival, by a resize")
    {
        const DrawableGateRelease release;
        const auto timedOut = acquireAndCancel(device, *swapchain, std::chrono::milliseconds(20));
        REQUIRE(timedOut.error.has_value());
        CHECK(*timedOut.error == rachis::ErrorCode::timeout);
        REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));

        rxMetalTestSetDrawableSize(layer, 32, 24);
        REQUIRE(device.resizeSwapchain(*swapchain, 32, 24).has_value());
        release.gate->release();
        waitForDiscards(discardedBefore + 1);
        CHECK(rachis::metal::test::discardedOrphanDrawables().load() == discardedBefore + 1);
    }

    SECTION("before arrival, by destroying the swapchain")
    {
        const DrawableGateRelease release;
        const auto timedOut = acquireAndCancel(device, *swapchain, std::chrono::milliseconds(20));
        REQUIRE(timedOut.error.has_value());
        CHECK(*timedOut.error == rachis::ErrorCode::timeout);
        REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));

        REQUIRE(device.destroySwapchain(*swapchain).has_value());
        swapchain = device.createSwapchain(swapchainDesc);
        REQUIRE(swapchain);
        release.gate->release();
        waitForDiscards(discardedBefore + 1);
        CHECK(rachis::metal::test::discardedOrphanDrawables().load() == discardedBefore + 1);
    }

    SECTION("after arrival, by a resize")
    {
        {
            const DrawableGateRelease release;
            const auto timedOut = acquireAndCancel(device, *swapchain, std::chrono::milliseconds(20));
            REQUIRE(timedOut.error.has_value());
            CHECK(*timedOut.error == rachis::ErrorCode::timeout);
            REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));
            release.gate->release();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        rxMetalTestSetDrawableSize(layer, 32, 24);
        REQUIRE(device.resizeSwapchain(*swapchain, 32, 24).has_value());
        CHECK(rachis::metal::test::discardedOrphanDrawables().load() == discardedBefore + 1);
    }

    SECTION("repeated abandonment beyond the drawable pool size recovers cleanly")
    {
        constexpr std::uint64_t abandonCount = 4;
        for (std::uint64_t index = 0; index < abandonCount; ++index)
        {
            const DrawableGateRelease release;
            const auto timedOut = acquireAndCancel(device, *swapchain, std::chrono::milliseconds(20));
            REQUIRE(timedOut.error.has_value());
            CHECK(*timedOut.error == rachis::ErrorCode::timeout);
            REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));

            const std::uint32_t width = (index % 2 == 0) ? 32U : 64U;
            const std::uint32_t height = (index % 2 == 0) ? 24U : 48U;
            rxMetalTestSetDrawableSize(layer, width, height);
            REQUIRE(device.resizeSwapchain(*swapchain, width, height).has_value());
            release.gate->release();
            waitForDiscards(discardedBefore + index + 1);
        }
        CHECK(rachis::metal::test::discardedOrphanDrawables().load() == discardedBefore + abandonCount);
    }

    const auto next = presentFrameOnWorker(device, *swapchain);
    CHECK(next.acquired);
    CHECK(next.presented);

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal acquire right after a window is restored does not see stale cached visibility",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "restore surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "restore drawable",
    });
    REQUIRE(swapchain);
    const InjectedMiniaturize window;
    const auto first = presentFrameOnWorker(device, *swapchain);
    REQUIRE(first.presented);
    REQUIRE_FALSE(acquireAndCancel(device, *swapchain).error.has_value());

    InjectedMiniaturize::minimize();
    const auto minimized = presentFrameOnWorker(device, *swapchain);
    REQUIRE(minimized.acquireError.has_value());
    CHECK(*minimized.acquireError == rachis::ErrorCode::notReady);

    SECTION("a restore reported before occlusionState catches up lets the next frame through")
    {
        rachis::metal::test::injectedWindowMiniaturized().store(false, std::memory_order_release);
        rxMetalTestPostWindowDeminiaturize();
        const auto restored = presentFrameOnWorker(device, *swapchain);
        CHECK_FALSE(restored.acquireError.has_value());
        CHECK(restored.presented);

        rxMetalTestPostWindowOcclusionChange();
        const auto covered = acquireAndCancel(device, *swapchain);
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);
        CHECK(covered.elapsed < occludedAcquireBound);

        InjectedOcclusion::set(false);
        const auto shown = presentFrameOnWorker(device, *swapchain);
        CHECK(shown.presented);
    }

    SECTION("an acquire on the main thread before the restore notification reaches the surface")
    {
        InjectedMiniaturize::restoreSilently();
        auto image = device.acquireNextImage(*swapchain);
        REQUIRE(image);
        const auto status = presentAcquired(device, *swapchain, *image);
        REQUIRE(status.has_value());
        CHECK(*status == rachis::PresentStatus::presented);
    }

    SECTION("a worker acquire before the restore notification asks the main thread to re-read")
    {
        InjectedMiniaturize::restoreSilently();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const auto started = std::chrono::steady_clock::now();
        static_cast<void>(presentFrameOnWorker(device, *swapchain));
        rxMetalTestDrainMainQueue();
        const auto next = presentFrameOnWorker(device, *swapchain);
        CHECK(next.presented);
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(200));
    }

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal occlusion does not block a surface until its first present",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "first present surface",
    });
    REQUIRE(surface);
    const InjectedOcclusion occlusion;
    InjectedOcclusion::set(true);
    rxMetalTestDrainMainQueue();

    auto caps = device.querySurfaceCapabilities(*surface);
    REQUIRE(caps);
    CHECK(caps->preferredWidth == 64);
    CHECK(caps->preferredHeight == 48);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "first present drawable",
    });
    REQUIRE(swapchain);
    auto timing = device.querySwapchainFrameTiming(*swapchain);
    REQUIRE(timing);
    CHECK_FALSE(timing->hidden);

    SECTION("an occluded surface acquires and presents its first frame, then reports notReady")
    {
        const auto first = presentFrameOnWorker(device, *swapchain);
        CHECK_FALSE(first.acquireError.has_value());
        CHECK(first.acquired);
        CHECK(first.presented);

        const auto covered = acquireAndCancel(device, *swapchain);
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);
        CHECK(covered.elapsed < occludedAcquireBound);
        timing = device.querySwapchainFrameTiming(*swapchain);
        REQUIRE(timing);
        CHECK(timing->hidden);

        InjectedOcclusion::set(false);
        const auto shown = presentFrameOnWorker(device, *swapchain);
        CHECK(shown.acquired);
        CHECK(shown.presented);
    }

    SECTION("a canceled first acquire leaves the surface ungated")
    {
        const auto canceled = acquireAndCancel(device, *swapchain);
        CHECK_FALSE(canceled.error.has_value());
        const auto first = presentFrameOnWorker(device, *swapchain);
        CHECK(first.presented);
    }

    SECTION("a recreated swapchain keeps the gate once the surface has presented")
    {
        const auto first = presentFrameOnWorker(device, *swapchain);
        REQUIRE(first.presented);
        REQUIRE(device.waitIdle().has_value());
        REQUIRE(device.destroySwapchain(*swapchain).has_value());
        swapchain = device.createSwapchain({
            .surface = *surface,
            .width = 64,
            .height = 48,
            .imageCount = 1,
            .format = rachis::Format::bgra8Unorm,
            .usage = rachis::TextureUsage::renderTarget,
            .presentMode = rachis::PresentMode::fifo,
            .label = "recreated drawable",
        });
        REQUIRE(swapchain);
        const auto covered = acquireAndCancel(device, *swapchain);
        REQUIRE(covered.error.has_value());
        CHECK(*covered.error == rachis::ErrorCode::notReady);
        CHECK(covered.elapsed < occludedAcquireBound);
    }

    SECTION("a hidden view still blocks a surface that has never presented")
    {
        rxMetalTestSetViewHidden(view, true);
        rxMetalTestDrainMainQueue();
        const auto hidden = acquireAndCancel(device, *swapchain);
        REQUIRE(hidden.error.has_value());
        CHECK(*hidden.error == rachis::ErrorCode::notReady);
        CHECK(hidden.elapsed < occludedAcquireBound);
        rxMetalTestSetViewHidden(view, false);
        rxMetalTestDrainMainQueue();
    }

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal untimed acquire returns notReady promptly while CAMetalLayer withholds drawables",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateLayer(64, 48);
    void* const view = rxMetalTestCreateView(layer);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "starved surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "starved drawable",
    });
    REQUIRE(swapchain);

    {
        const DrawableGateRelease release;
        const auto first = acquireAndCancel(device, *swapchain);
        REQUIRE(first.error.has_value());
        CHECK(*first.error == rachis::ErrorCode::notReady);
        CHECK(first.elapsed < std::chrono::milliseconds(400));
        REQUIRE(release.gate->waitForEntry(std::chrono::seconds(10)));

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const auto starved = acquireAndCancel(device, *swapchain);
            REQUIRE(starved.error.has_value());
            CHECK(*starved.error == rachis::ErrorCode::notReady);
            CHECK(starved.elapsed < std::chrono::milliseconds(40));
        }

        const auto started = std::chrono::steady_clock::now();
        auto timed = device.acquireNextImage(*swapchain, std::chrono::milliseconds(50));
        const auto elapsed = std::chrono::steady_clock::now() - started;
        REQUIRE_FALSE(timed);
        CHECK(timed.error().code == rachis::ErrorCode::timeout);
        CHECK(elapsed >= std::chrono::milliseconds(45));
        CHECK(elapsed < std::chrono::milliseconds(50) + std::chrono::milliseconds(20));
    }

    const auto released = std::chrono::steady_clock::now();
    WorkerFrame recovered;
    while (!recovered.acquired && std::chrono::steady_clock::now() - released < std::chrono::milliseconds(500))
    {
        recovered = presentFrameOnWorker(device, *swapchain);
    }
    CHECK(recovered.acquired);
    CHECK(recovered.presented);

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(view);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal acquire and present treat a window covered by another window as occluded",
          "[size:large][requires:InteractiveDesktop][rhi][metal][surface][gpu][regression]")
{
    if (rxMetalTestScreenCount() == 0)
    {
        SKIP("No screen is attached to this session.");
    }
    void* const layer = rxMetalTestCreateLayer(160, 120);
    void* view = nullptr;
    void* const window = rxMetalTestCreateWindow(layer, 200.0, 200.0, 160.0, 120.0, &view);
    REQUIRE(window != nullptr);
    if (!rxMetalTestWaitForWindowOcclusion(window, false, 5.0))
    {
        rxMetalTestOrderWindowOut(window);
        rxMetalTestRelease(view);
        rxMetalTestRelease(window);
        rxMetalTestRelease(layer);
        SKIP("The window server did not report the test window as visible.");
    }

    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .displayHandle = view,
        .label = "covered window",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 160,
        .height = 120,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "covered window drawable",
    });
    REQUIRE(swapchain);
    const auto visible = presentFrameOnWorker(device, *swapchain);
    CHECK(visible.acquired);
    CHECK(visible.presented);

    auto image = device.acquireNextImage(*swapchain);
    REQUIRE(image);
    void* const cover = rxMetalTestCreateCoverWindow(100.0, 100.0, 400.0, 400.0);
    REQUIRE(cover != nullptr);
    if (rxMetalTestWaitForWindowOcclusion(window, true, 2.0))
    {
        const auto status = presentAcquired(device, *swapchain, *image);
        REQUIRE(status.has_value());
        CHECK(*status == rachis::PresentStatus::occluded);

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            TimedAcquire covered;
            std::thread worker([&] { covered = acquireAndCancel(device, *swapchain); });
            worker.join();
            REQUIRE(covered.error.has_value());
            CHECK(*covered.error == rachis::ErrorCode::notReady);
            CHECK(covered.elapsed < occludedAcquireBound);
        }
        const auto onMain = acquireAndCancel(device, *swapchain);
        REQUIRE(onMain.error.has_value());
        CHECK(*onMain.error == rachis::ErrorCode::notReady);
        CHECK(onMain.elapsed < occludedAcquireBound);
    }
    else
    {
        WARN("The window server still reports the covered window as visible; checking the drawable starvation bound.");
        REQUIRE(device.cancelSwapchainImage(*swapchain).has_value());
        const auto coveredUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (std::chrono::steady_clock::now() < coveredUntil)
        {
            TimedAcquire covered;
            std::thread worker([&] { covered = acquireAndCancel(device, *swapchain); });
            worker.join();
            CHECK(covered.elapsed < std::chrono::milliseconds(400));
            if (covered.error.has_value())
            {
                CHECK(*covered.error == rachis::ErrorCode::notReady);
            }
        }
    }

    rxMetalTestOrderWindowOut(cover);
    REQUIRE(rxMetalTestWaitForWindowOcclusion(window, false, 5.0));
    rxMetalTestDrainMainQueue();
    const auto shown = presentFrameOnWorker(device, *swapchain);
    CHECK(shown.acquired);
    CHECK(shown.presented);

    REQUIRE(device.waitIdle().has_value());
    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestOrderWindowOut(window);
    rxMetalTestRelease(cover);
    rxMetalTestRelease(view);
    rxMetalTestRelease(window);
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

namespace
{

    struct FirstPresentWindow final
    {
        void* layer = nullptr;
        void* view = nullptr;
        void* window = nullptr;
    };

    void releaseFirstPresentWindow(const FirstPresentWindow& host)
    {
        rxMetalTestOrderWindowOut(host.window);
        rxMetalTestRelease(host.view);
        rxMetalTestRelease(host.window);
        rxMetalTestRelease(host.layer);
    }

    void presentFirstFrameBeforeShowing(const FirstPresentWindow& host, void* cover, const char* label)
    {
        auto created = rachis::createDevice(metalDesc());
        REQUIRE(created);
        auto device = std::move(*created);
        auto surface = device.createSurface({
            .kind = rachis::SurfaceKind::caMetalLayer,
            .windowHandle = host.layer,
            .displayHandle = host.view,
            .label = label,
        });
        REQUIRE(surface);
        auto swapchain = device.createSwapchain({
            .surface = *surface,
            .width = 160,
            .height = 120,
            .imageCount = 1,
            .format = rachis::Format::bgra8Unorm,
            .usage = rachis::TextureUsage::renderTarget,
            .presentMode = rachis::PresentMode::fifo,
            .label = label,
        });
        REQUIRE(swapchain);

        const auto started = std::chrono::steady_clock::now();
        const auto first = presentFrameOnWorker(device, *swapchain);
        CHECK(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(400));
        CHECK_FALSE(first.acquireError.has_value());
        CHECK(first.acquired);
        CHECK(first.presented);

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            TimedAcquire hidden;
            std::thread worker([&] { hidden = acquireAndCancel(device, *swapchain); });
            worker.join();
            REQUIRE(hidden.error.has_value());
            CHECK(*hidden.error == rachis::ErrorCode::notReady);
            CHECK(hidden.elapsed < occludedAcquireBound);
        }

        if (cover != nullptr)
        {
            rxMetalTestOrderWindowOut(cover);
        }
        else
        {
            rxMetalTestOrderWindowFront(host.window);
        }
        if (rxMetalTestWaitForWindowOcclusion(host.window, false, 5.0))
        {
            rxMetalTestDrainMainQueue();
            const auto shown = presentFrameOnWorker(device, *swapchain);
            CHECK(shown.acquired);
            CHECK(shown.presented);
        }
        else
        {
            WARN("The window server did not report the shown window as visible; skipping the recovery check.");
        }

        REQUIRE(device.waitIdle().has_value());
        REQUIRE(device.destroySwapchain(*swapchain).has_value());
        REQUIRE(device.destroySurface(*surface).has_value());
        CHECK(device.diagnosticCounts().errors == 0);
    }

} // namespace

TEST_CASE("Metal presents the first frame of a window that opens under a floating window",
          "[size:large][requires:InteractiveDesktop][rhi][metal][surface][gpu][regression]")
{
    if (rxMetalTestScreenCount() == 0)
    {
        SKIP("No screen is attached to this session.");
    }
    void* const cover = rxMetalTestCreateCoverWindow(100.0, 100.0, 400.0, 400.0);
    REQUIRE(cover != nullptr);
    FirstPresentWindow host{.layer = rxMetalTestCreateLayer(160, 120)};
    host.window = rxMetalTestCreateWindow(host.layer, 200.0, 200.0, 160.0, 120.0, &host.view);
    REQUIRE(host.window != nullptr);
    if (!rxMetalTestWaitForWindowOcclusion(host.window, true, 2.0))
    {
        rxMetalTestOrderWindowOut(cover);
        rxMetalTestRelease(cover);
        releaseFirstPresentWindow(host);
        SKIP("The window server did not report the window under the floating window as occluded.");
    }

    presentFirstFrameBeforeShowing(host, cover, "window opened under a floating window");

    rxMetalTestRelease(cover);
    releaseFirstPresentWindow(host);
}

TEST_CASE("Metal presents the first frame of a window before it is ordered front",
          "[size:large][requires:InteractiveDesktop][rhi][metal][surface][gpu][regression]")
{
    if (rxMetalTestScreenCount() == 0)
    {
        SKIP("No screen is attached to this session.");
    }
    FirstPresentWindow host{.layer = rxMetalTestCreateLayer(160, 120)};
    host.window = rxMetalTestCreateUnorderedWindow(host.layer, 200.0, 200.0, 160.0, 120.0, &host.view);
    REQUIRE(host.window != nullptr);
    CHECK(rxMetalTestWindowOccluded(host.window));

    presentFirstFrameBeforeShowing(host, nullptr, "window not yet ordered front");

    releaseFirstPresentWindow(host);
}

TEST_CASE("Metal acquires the first frame after each restore in a minimize and restore loop",
          "[size:large][requires:InteractiveDesktop][rhi][metal][surface][gpu][regression]")
{
    if (rxMetalTestScreenCount() == 0)
    {
        SKIP("No screen is attached to this session.");
    }
    FirstPresentWindow host{.layer = rxMetalTestCreateLayer(160, 120)};
    host.window = rxMetalTestCreateWindow(host.layer, 200.0, 200.0, 160.0, 120.0, &host.view);
    REQUIRE(host.window != nullptr);
    {
        auto created = rachis::createDevice(metalDesc());
        REQUIRE(created);
        auto device = std::move(*created);
        auto surface = device.createSurface({
            .kind = rachis::SurfaceKind::caMetalLayer,
            .windowHandle = host.layer,
            .displayHandle = host.view,
            .label = "minimize loop",
        });
        REQUIRE(surface);
        auto swapchain = device.createSwapchain({
            .surface = *surface,
            .width = 160,
            .height = 120,
            .imageCount = 1,
            .format = rachis::Format::bgra8Unorm,
            .usage = rachis::TextureUsage::renderTarget,
            .presentMode = rachis::PresentMode::fifo,
            .label = "minimize loop",
        });
        REQUIRE(swapchain);
        REQUIRE(presentFrameOnWorker(device, *swapchain).presented);

        // Each miniaturize or deminiaturize waits for the window server's animation (about 0.5 s), and a stale
        // cached visibility already fails the first restore, so a few cycles prove the round trip repeats.
        constexpr int cycles = 6;
        int restoredFrames = 0;
        int completedCycles = 0;
        for (int cycle = 0; cycle < cycles; ++cycle)
        {
            if (!rxMetalTestSetWindowMiniaturized(host.window, true, 3.0))
            {
                break;
            }
            const auto minimized = presentFrameOnWorker(device, *swapchain);
            CHECK_FALSE(minimized.presented);
            if (!rxMetalTestSetWindowMiniaturized(host.window, false, 3.0))
            {
                break;
            }
            const auto restored = presentFrameOnWorker(device, *swapchain);
            INFO("cycle " << cycle);
            CHECK_FALSE(restored.acquireError.has_value());
            restoredFrames += restored.presented ? 1 : 0;
            ++completedCycles;
        }
        if (completedCycles == 0)
        {
            WARN("The window server did not minimize the test window; skipping the minimize and restore loop.");
        }
        CHECK(restoredFrames == completedCycles);

        REQUIRE(device.waitIdle().has_value());
        REQUIRE(device.destroySwapchain(*swapchain).has_value());
        REQUIRE(device.destroySurface(*surface).has_value());
        CHECK(device.diagnosticCounts().errors == 0);
    }
    releaseFirstPresentWindow(host);
}

TEST_CASE("Metal surfaces leave the CAMetalLayer unchanged until a swapchain configures it",
          "[size:large][rhi][metal][surface][gpu][regression]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateUnconfiguredLayer(64, 48);
    const auto initial = rxMetalTestQueryLayerState(layer);
    REQUIRE_FALSE(initial.hasDevice);
    REQUIRE(initial.rgba16Float);
    REQUIRE_FALSE(initial.framebufferOnly);
    REQUIRE(initial.name.empty());

    auto probe = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .label = "probe surface",
    });
    REQUIRE(probe);
    auto caps = device.querySurfaceCapabilities(*probe);
    REQUIRE(caps);
    const auto probed = rxMetalTestQueryLayerState(layer);
    CHECK_FALSE(probed.hasDevice);
    CHECK(probed.rgba16Float);
    CHECK_FALSE(probed.framebufferOnly);
    CHECK(probed.name.empty());
    REQUIRE(device.destroySurface(*probe).has_value());

    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .label = "configured surface",
    });
    REQUIRE(surface);
    auto swapchain = device.createSwapchain({
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 1,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::fifo,
        .label = "configured drawable",
    });
    REQUIRE(swapchain);
    const auto configured = rxMetalTestQueryLayerState(layer);
    CHECK(configured.hasDevice);
    CHECK(configured.bgra8Unorm);
    CHECK(configured.framebufferOnly);
    CHECK(configured.displaySyncEnabled);
    CHECK(configured.name == "configured surface");

    REQUIRE(device.destroySwapchain(*swapchain).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}

TEST_CASE("Metal swapchains honor drawable counts independently of display sync and resize",
          "[size:large][rhi][metal][surface][gpu]")
{
    auto created = rachis::createDevice(metalDesc());
    REQUIRE(created);
    auto device = std::move(*created);

    void* const layer = rxMetalTestCreateUnconfiguredLayer(64, 48);
    auto surface = device.createSurface({
        .kind = rachis::SurfaceKind::caMetalLayer,
        .windowHandle = layer,
        .label = "immediate surface",
    });
    REQUIRE(surface);
    auto caps = device.querySurfaceCapabilities(*surface);
    REQUIRE(caps);
    CHECK(caps->minImageCount == 2);
    CHECK(caps->maxImageCount == 3);
    REQUIRE(rachis::supportsPresentMode(caps->presentModes, rachis::PresentMode::immediate));

    const rachis::SwapchainDesc immediateDesc{
        .surface = *surface,
        .width = 64,
        .height = 48,
        .imageCount = 3,
        .format = rachis::Format::bgra8Unorm,
        .usage = rachis::TextureUsage::renderTarget,
        .presentMode = rachis::PresentMode::immediate,
        .label = "immediate drawable",
    };
    auto swapchain = device.createSwapchain(immediateDesc);
    REQUIRE(swapchain);
    CHECK_FALSE(rxMetalTestQueryLayerState(layer).displaySyncEnabled);
    CHECK(rxMetalTestQueryLayerState(layer).maximumDrawableCount == 3);
    auto info = device.querySwapchainPresentation(*swapchain);
    REQUIRE(info);
    CHECK(info->imageCount == 3);
    CHECK(info->framesInFlightBound == 3);
    CHECK(info->presentMode == rachis::PresentMode::immediate);

    auto image = device.acquireNextImage(*swapchain);
    REQUIRE(image);
    REQUIRE(device.cancelSwapchainImage(*swapchain).has_value());

    rxMetalTestSetDrawableSize(layer, 32, 24);
    REQUIRE(device.resizeSwapchain(*swapchain, 32, 24).has_value());
    CHECK_FALSE(rxMetalTestQueryLayerState(layer).displaySyncEnabled);
    CHECK(rxMetalTestQueryLayerState(layer).maximumDrawableCount == 3);
    REQUIRE(device.destroySwapchain(*swapchain).has_value());

    auto fifoDesc = immediateDesc;
    fifoDesc.width = 32;
    fifoDesc.height = 24;
    fifoDesc.imageCount = 2;
    fifoDesc.presentMode = rachis::PresentMode::fifo;
    auto fifo = device.createSwapchain(fifoDesc);
    REQUIRE(fifo);
    CHECK(rxMetalTestQueryLayerState(layer).displaySyncEnabled);
    CHECK(rxMetalTestQueryLayerState(layer).maximumDrawableCount == 2);
    REQUIRE(device.destroySwapchain(*fifo).has_value());
    REQUIRE(device.destroySurface(*surface).has_value());
    rxMetalTestRelease(layer);
    CHECK(device.diagnosticCounts().errors == 0);
}
