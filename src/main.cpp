#include "app/runtime.hpp"
#include "config/store.hpp"
#include "layout/book.hpp"
#include "media/timebase.hpp"
#include "mxlio/engine.hpp"
#include "nmos/node.hpp"
#include "ops/api.hpp"
#include "ops/httpserver.hpp"
#include "media/cuda_compose.hpp"
#include "media/preview.hpp"
#include "media/publisher.hpp"
#include "ops/child.hpp"
#include "ops/mediamtx.hpp"
#include "ops/metrics.hpp"
#include "util/logging.hpp"
#include "version.hpp"

#ifdef MV_HAS_UI
#include "ops/webui_generated.hpp"
#endif

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace
{
std::atomic<bool> gStop{false};

void onSignal(int)
{
    gStop.store(true);
}

std::map<std::string, std::string> environmentMap()
{
    std::map<std::string, std::string> env;
    for (char** cursor = environ; cursor != nullptr && *cursor != nullptr; ++cursor)
    {
        std::string entry(*cursor);
        auto const eq = entry.find('=');
        if (eq != std::string::npos)
        {
            env.emplace(entry.substr(0, eq), entry.substr(eq + 1));
        }
    }
    return env;
}

// Tries for 5 s, because an instance that is being replaced may still hold the port.
bool portFree(int port, int type)
{
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    for (int i = 0; i < 20; ++i)
    {
        int const fd = ::socket(AF_INET, type, 0);
        int const one = 1;
        if (type == SOCK_STREAM)
        {
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        }
        bool const bound = ::bind(fd, reinterpret_cast<sockaddr const*>(&addr), sizeof(addr)) == 0;
        ::close(fd);
        if (bound)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return false;
}

// Throws when the start would fail with this configuration. Only asked for the settings saved in the UI.
class StartCheck
{
public:
    void operator()(mv::Config const& config)
    {
        if (config.backend == "cuda" && (!mv::cudaSupportCompiled() || !mv::cudaRuntimeAvailable()))
        {
            throw mv::ConfigError("MV_BACKEND=cuda, but there is no CUDA device");
        }
        mv::checkOutputDomain(config);
        std::error_code ec;
        auto directory = std::filesystem::path(config.outputDomainDir);
        while (directory.has_relative_path() && !std::filesystem::exists(directory, ec))
        {
            directory = directory.parent_path();
        }
        if (!std::filesystem::is_directory(directory, ec) || ::access(directory.c_str(), W_OK) != 0)
        {
            throw mv::ConfigError("cannot write MV_OUTPUT_DOMAIN_DIR " + config.outputDomainDir);
        }
        requirePort("WEB_PORT", config.webPort, SOCK_STREAM);
        if (config.nmosEnable)
        {
            requirePort("NMOS_PORT", config.nmosPort, SOCK_STREAM);
        }
        if (config.tslEnable)
        {
            requirePort("TSL_UDP_PORT", config.tslUdpPort, SOCK_DGRAM);
            requirePort("TSL_TCP_PORT", config.tslTcpPort, SOCK_STREAM);
        }
    }

private:
    void requirePort(std::string const& name, int port, int type)
    {
        auto const [it, isNew] = free_.try_emplace({port, type}, false);
        if (isNew)
        {
            it->second = portFree(port, type);
        }
        if (!it->second)
        {
            throw mv::ConfigError(name + " " + std::to_string(port) + " is in use");
        }
    }

    std::map<std::pair<int, int>, bool> free_;
};
} // namespace

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0)
        {
            std::cout << "mxl-multiviewer " << MV_VERSION << "\n"
                      << "MXL pin " << MV_MXL_REVISION << "\n"
                      << "Usage: mxl-multiviewer [--config FILE]\n"
                      << "Configuration: environment > MV_CONFIG_FILE > defaults. See SPECIFICATION.md.\n";
            return 0;
        }
    }
    auto env = environmentMap();
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc && env.count("MV_CONFIG_FILE") == 0)
        {
            env["MV_CONFIG_FILE"] = argv[++i];
        }
    }
    mv::setLogFormatJson(true);
    try
    {
        mv::ConfigStore store(env, std::nullopt);
        if (auto const stateDir = store.effectiveConfig().stateDir; !store.hasFileLayer())
        {
            std::filesystem::create_directories(stateDir);
            StartCheck check;
            store.openSaved(stateDir, std::ref(check));
        }
        auto config = store.effectiveConfig();
        mv::setLogLevel(mv::parseLogLevel(config.logLevel));
        mv::setLogFormatJson(config.logFormat != "text");
        if (auto const keys = store.fromFile(); !keys.empty())
        {
            std::string names;
            for (auto const& key : keys)
            {
                names += (names.empty() ? "" : ", ") + key;
            }
            mv::logInfo("settings_from_file", {{"file", *store.filePath()}, {"settings", names}});
        }
        // Local time of the clock tiles (§6.2): MV_TIMEZONE beats TZ. Set before any thread starts.
        if (!config.timezone.empty())
        {
            setenv("TZ", config.timezone.c_str(), 1);
        }
        tzset();
        mv::logInfo("time_zone", {{"zone", mv::localZoneName()}, {"utc_offset_s", std::to_string(mv::utcOffsetSeconds())}});
#if !defined(MV_WITH_NMOS)
        if (config.nmosEnable)
        {
            mv::logError("config", {{"error", "NMOS_ENABLE=true but this binary was built without nmos-cpp"}});
            return 78;
        }
#endif
        if (config.backend == "cuda" && !mv::cudaSupportCompiled())
        {
            mv::logError("config", {{"error", "MV_BACKEND=cuda but this binary has no CUDA backend"}});
            return 78;
        }
        std::filesystem::create_directories(config.stateDir);
        mv::RuntimeModel runtime(config);
        auto layoutsPath = config.layoutsFile.empty() ? config.stateDir + "/layouts.json" : config.layoutsFile;
        mv::LayoutBookStore layouts(config.maxInputs, config.activeLayout, layoutsPath);
        // A head starts on a layout set in the environment, else its start layout, else its
        // saved layout, else MV_OUT<h>_LAYOUT, else the book's active layout (SPECIFICATION.md §6.1).
        for (int head = 1; head <= config.outputs; ++head)
        {
            auto const& configured = config.heads[static_cast<std::size_t>(head - 1)];
            auto const start = layouts.startLayout(head, configured.layout, configured.layoutSet, store.pinnedLayout(head).value_or(""));
            runtime.setHeadLayout(head, start);
            mv::logInfo("head_layout", {{"head", std::to_string(head)}, {"layout", start}});
        }
        mv::Metrics metrics;
        // MXL time is TAI: with a wrong kernel offset every grain index is off. It is reported, and the start goes on.
        auto const taiOffset = mv::taiOffsetSeconds();
        runtime.setTimingTrusted(taiOffset == mv::kTaiUtcOffsetS);
        if (!runtime.timingTrusted())
        {
            mv::logError("timing_untrusted", {{"tai_offset_s", std::to_string(taiOffset)}, {"expected_s", std::to_string(mv::kTaiUtcOffsetS)}});
        }
        metrics.set("timing_trusted", {}, runtime.timingTrusted() ? 1 : 0);
        // Pictures of image tiles: stored under the state folder, URLs fetched off the render path.
        mv::ImageStore images(config.stateDir + "/images");
        // Preview (§8.4): JPEG per head, or one WebRTC mosaic of the heads. Never both. The mosaic
        // outlives the engine, whose head threads draw into it.
        auto const preview = mv::previewPlan(config);
        auto const mosaic = preview.webrtc ? std::make_unique<mv::PreviewMosaic>(config.outputs) : nullptr;
        mv::Engine engine(config, runtime, layouts, metrics, images);
        mv::NmosNode node(config, [&](int input, bool video, bool enable, std::string domain, std::string flow, std::string sender) {
            engine.setRoute(input, video, enable, std::move(domain), std::move(flow), std::move(sender));
        },
            [&](int head, bool video, bool enable, std::string const& client) { engine.setSender(head, video, enable, client); },
            [&](int head, bool video) { return engine.senderEnabled(head, video); });
        engine.setFlowCallback([&](int head, std::string const& videoFlow, std::string const& audioFlow, mv::VideoFormat const& format) {
            node.updateOutputFlow(head, videoFlow, audioFlow, format);
        });
        mv::Api api(config, store, layouts, runtime, metrics);
        api.setImages(images);
#ifdef MV_HAS_UI
        api.setIndexPage(std::string(mv::webui::indexHtml()));
#endif
        metrics.set("preview_mode", {{"mode", "jpeg"}}, preview.jpeg ? 1 : 0);
        metrics.set("preview_mode", {{"mode", "webrtc"}}, preview.webrtc ? 1 : 0);
        std::unique_ptr<mv::PreviewPublisher> publisher;
        mv::ChildProcess mediamtx("mediamtx");
        if (preview.webrtc)
        {
            engine.setPreviewMosaic(mosaic.get());
            metrics.set("preview_publish_mode", {{"mode", "own"}}, preview.ownMediamtx ? 1 : 0);
            metrics.set("preview_publish_mode", {{"mode", "shared"}}, preview.ownMediamtx ? 0 : 1);
            mv::logInfo("preview", {{"mode", "webrtc"}, {"publish", preview.ownMediamtx ? "own" : "shared"}, {"url", preview.publishUrl}});
        }
        if (preview.ownMediamtx)
        {
            // Own mode: the image's MediaMTX runs as a supervised child with the generated config.
            auto const path = config.stateDir + "/mediamtx.yml";
            std::ofstream yml(path, std::ios::binary | std::ios::trunc);
            yml << mv::renderMediamtxConfig(config);
            if (!yml.flush())
            {
                mv::logError("mediamtx_config_failed", {{"path", path}});
                return 75;
            }
            mediamtx.start({"mediamtx", path});
        }
        api.setPreviewStatus([&] {
            auto status = publisher ? publisher->status() : mv::PreviewStatus{};
            status.mediamtxRunning = mediamtx.running();
            status.mediamtxRestarts = mediamtx.restarts();
            return status;
        });
        mv::HttpServer http;
        try
        {
            mv::checkOutputDomain(config);
            node.start();
            engine.start();
            // Routes restored from routes.json; outside the engine's route lock, because
            // an IS-05 activation takes the NMOS model lock first and the route lock second.
            for (auto const& route : engine.routes())
            {
                node.restoreRoute(route.input, route.video, route.enable, route.domainId, route.flowId, route.senderId);
            }
            http.start(config.webPort, [&](mv::HttpRequest const& request) {
                if (!config.webEnable && (request.path == "/" || request.path == "/index.html" || request.path == "/preview.jpg"))
                {
                    mv::HttpResponse hidden;
                    hidden.status = 404;
                    hidden.contentType = "text/plain";
                    hidden.body = "web ui disabled";
                    return hidden;
                }
                if (request.path == "/" || request.path == "/index.html")
                {
                    mv::HttpResponse page;
                    page.contentType = "text/html; charset=utf-8";
#ifdef MV_HAS_UI
                    page.body = std::string(mv::webui::indexHtml());
#else
                    page.body = "<!doctype html><title>mxl-multiviewer</title><p>UI was not embedded. API is at /api/v1/info.</p>";
#endif
                    return page;
                }
                return api.handle(request);
            });
            if (preview.webrtc)
            {
                // NVENC in the compositor's CUDA context on the CUDA backend.
                publisher = std::make_unique<mv::PreviewPublisher>(*mosaic, preview.publishUrl, config.previewFps, engine.usesCuda());
                publisher->start([&metrics](double seconds) { metrics.observe("preview_encode_seconds", {}, seconds); });
            }
        }
        catch (mv::ConfigError const& ex)
        {
            engine.stop(); // its threads use the node, which is destroyed first
            mv::logError("startup", {{"error", ex.what()}});
            return 78;
        }
        catch (std::exception const& ex)
        {
            engine.stop();
            mv::logError("startup", {{"error", ex.what()}});
            return 75;
        }
        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
        mv::logInfo("ready", {{"web", std::to_string(config.webPort)}, {"nmos", std::to_string(config.nmosPort)}});
        auto nextEvents = std::chrono::steady_clock::now();
        // gpu_memory_bytes: one RM control every 30 s instead of one per composed frame (1.4.2: 50/s per head).
        constexpr auto kGpuMemorySample = std::chrono::seconds(30);
        auto nextGpuMemory = std::chrono::steady_clock::now() + kGpuMemorySample;
        // The UI's status (about 5 to 20 KB, with the inputs, outputs and alarms) goes to
        // every open browser at most 10 times a second; at the overlay rate (about 20/s) it was
        // up to about 0.4 MB/s per browser, more than a browser behind an ingress could take (1.4.7).
        int const eventMs = std::max(100, 1000 / std::max(1, config.overlayHz));
        std::uint64_t droppedClients = 0;
        metrics.inc("web_clients_dropped_total", {}, 0);
        while (!gStop.load())
        {
            runtime.setNmosUp(node.registered());
            metrics.set("nmos_registry_up", {}, runtime.nmosUp() ? 1 : 0);
            if (publisher)
            {
                auto const status = publisher->status();
                for (char const* state : {"connecting", "publishing", "error"})
                {
                    metrics.set("preview_publish_state", {{"state", state}}, status.state == state ? 1 : 0);
                }
                for (char const* encoder : {"nvenc", "x264"})
                {
                    metrics.set("preview_encoder", {{"encoder", encoder}}, status.encoder == encoder ? 1 : 0);
                }
                metrics.set("preview_frames_total", {}, static_cast<double>(status.frames));
            }
            auto const now = std::chrono::steady_clock::now();
            if (now >= nextGpuMemory)
            {
                engine.sampleGpuMemory();
                nextGpuMemory = now + kGpuMemorySample;
            }
            if (now >= nextEvents)
            {
                http.broadcast(api.eventsJson());
                nextEvents = now + std::chrono::milliseconds(eventMs);
                if (auto const dropped = http.droppedClients(); dropped > droppedClients)
                {
                    metrics.inc("web_clients_dropped_total", {}, static_cast<double>(dropped - droppedClients));
                    droppedClients = dropped;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        std::atomic<bool> finished{false};
        std::thread watchdog([&] {
            for (int i = 0; i < config.shutdownTimeoutS * 10 && !finished.load(); ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (!finished.load())
            {
                _exit(143);
            }
        });
        http.stop();
        if (publisher)
        {
            publisher->stop();
        }
        engine.stop();
        node.stop();
        mediamtx.stop();
        if (config.cleanupOnExit)
        {
            engine.removeOwnDomain();
        }
        finished.store(true);
        watchdog.join();
        return 143;
    }
    catch (mv::ConfigError const& ex)
    {
        mv::logError("config", {{"error", ex.what()}});
        return 78;
    }
    catch (std::exception const& ex)
    {
        mv::logError("fatal", {{"error", ex.what()}});
        return 75;
    }
}
