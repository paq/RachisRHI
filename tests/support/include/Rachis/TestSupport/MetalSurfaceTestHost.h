#pragma once

#include <cstdint>
#include <string>

struct RxMetalTestLayerState final
{
    bool hasDevice = false;
    bool bgra8Unorm = false;
    bool rgba16Float = false;
    bool framebufferOnly = false;
    bool displaySyncEnabled = false;
    std::uint32_t maximumDrawableCount = 0;
    std::string name;
};

[[nodiscard]] void* rxMetalTestCreateLayer(std::uint32_t width, std::uint32_t height);
[[nodiscard]] void* rxMetalTestCreateView(void* layer);
[[nodiscard]] void* rxMetalTestCreateUnconfiguredLayer(std::uint32_t width, std::uint32_t height);
[[nodiscard]] RxMetalTestLayerState rxMetalTestQueryLayerState(void* layer);
[[nodiscard]] void* rxMetalTestCreateProbeView(void* layer);
[[nodiscard]] std::uint32_t rxMetalTestProbeViewOffMainAccesses();
[[nodiscard]] std::uint32_t rxMetalTestProbeViewAccesses();
void rxMetalTestArmProbeViewWindowNotification(bool armed);
bool rxMetalTestDrainMainQueue();
[[nodiscard]] void* rxMetalTestCreateLayerOnOtherDevice(void* nativeMetalDevice,
                                                        std::uint32_t width,
                                                        std::uint32_t height);
void rxMetalTestSetDrawableSize(void* layer, std::uint32_t width, std::uint32_t height);
void rxMetalTestSetContentsScale(void* layer, double scale);
void rxMetalTestSetViewHidden(void* view, bool hidden);
[[nodiscard]] std::uint32_t rxMetalTestScreenCount();
[[nodiscard]] std::uint32_t rxMetalTestDisplayRefreshHz();
void rxMetalTestRelease(void* object);
[[nodiscard]] void* rxMetalTestCreateNonLayerObject();
[[nodiscard]] bool rxMetalTestSupportsGpuTraceDocument();
[[nodiscard]] bool rxMetalTestAppKitStartedOnMainThread();
void rxMetalTestPumpMainRunLoop(double seconds);
[[nodiscard]] void* rxMetalTestCreateWindow(void* layer, double x, double y, double width, double height, void** view);
[[nodiscard]] void* rxMetalTestCreateCoverWindow(double x, double y, double width, double height);
[[nodiscard]] void* rxMetalTestCreateUnorderedWindow(
    void* layer, double x, double y, double width, double height, void** view);
void rxMetalTestOrderWindowFront(void* window);
void rxMetalTestOrderWindowOut(void* window);
[[nodiscard]] bool rxMetalTestWindowOccluded(void* window);
[[nodiscard]] bool rxMetalTestWaitForWindowOcclusion(void* window, bool occluded, double seconds);
void rxMetalTestPostWindowOcclusionChange();
void rxMetalTestPostWindowMiniaturize();
void rxMetalTestPostWindowDeminiaturize();
[[nodiscard]] bool rxMetalTestSetWindowMiniaturized(void* window, bool miniaturized, double seconds);
[[nodiscard]] bool rxMetalTestWindowNotificationNamesMatch();
