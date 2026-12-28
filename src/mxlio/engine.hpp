#pragma once

#include <functional>
#include <string>
#include <vector>

#include "app/runtime.hpp"
#include "config/config.hpp"
#include "layout/book.hpp"
#include "media/imagestore.hpp"
#include "media/preview.hpp"
#include "ops/metrics.hpp"

namespace mv
{
// One input route as restored from routes.json or set over IS-05.
struct RouteState
{
    int input = 0;
    bool video = true;
    bool enable = false;
    std::string domainId;
    std::string flowId;
    std::string senderId;
};

class Engine
{
public:
    Engine(Config config, RuntimeModel& runtime, LayoutBookStore& layouts, Metrics& metrics, ImageStore& images);
    ~Engine();

    void start();
    void stop();
    // Before the NMOS node starts: throws ConfigError when the output directory is a mirror, or belongs to
    // another domain than the configured one. Writes nothing.
    void checkOutputDomain();
    // Deletes this process's output domain directory. Refuses the scan root and mirror domains.
    void removeOwnDomain();
    void setRoute(int input, bool video, bool enable, std::string domainId, std::string flowId, std::string senderId);
    // IS-05 master_enable of an output's sender: false stops writing its flow and removes it, true writes it again.
    // `client` is for the log. Kept in senders.json. Without NMOS every sender is on, because nothing could switch it on again.
    void setSender(int head, bool video, bool enable, std::string const& client);
    [[nodiscard]] bool senderEnabled(int head, bool video) const;
    [[nodiscard]] std::string domainId() const;
    // Routes that are enabled or name a flow (a copy, taken under the route lock).
    [[nodiscard]] std::vector<RouteState> routes() const;
    void setFlowCallback(std::function<void(int head, std::string const& videoFlow, std::string const& audioFlow, VideoFormat const& format)> callback);
    // MV_PREVIEW_MODE=webrtc (§8.4): the heads put their picture into `mosaic` instead of encoding a JPEG.
    // Set before start(); the mosaic outlives the engine.
    void setPreviewMosaic(PreviewMosaic* mosaic);
    // True after start() when the heads compose on the GPU.
    [[nodiscard]] bool usesCuda() const;
    // Updates gpu_memory_bytes (cudaMemGetInfo). The caller rate-limits it (main loop: every 30 s);
    // start() samples once. No-op on the CPU backend.
    void sampleGpuMemory();

private:
    struct Impl;
    Impl* impl_;
};
} // namespace mv
