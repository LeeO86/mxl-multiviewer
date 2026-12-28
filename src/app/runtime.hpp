#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "config/config.hpp"
#include "control/tsl.hpp"

namespace mv
{
struct LegView
{
    bool enable = false;
    std::string domainId;
    std::string flowId;
    std::string senderId;
    std::string state = "not_routed";
    std::string reason;
    std::string format;
    std::string label;
    int width = 0;
    int height = 0;
    int rateNum = 0;
    int rateDen = 1;
    int channels = 0;
    bool interlaced = false;
    std::uint64_t grains = 0;
    std::uint64_t late = 0;
    std::uint64_t resyncs = 0;
    double latencyMs = 0;
};

// Index into InputView::alarmSinceMs, in the order of the alarm names (§6.3).
enum AlarmIndex : std::size_t
{
    kAlarmNoSignal = 0,
    kAlarmBlack,
    kAlarmFreeze,
    kAlarmSilence,
    kAlarmClip,
    kAlarmFormat,
    kAlarmCount
};

struct InputView
{
    int index = 1;
    LegView video;
    LegView audio;
    std::array<double, 16> ppmDbfs{};
    std::array<double, 16> holdDbfs{};
    std::array<double, 16> rmsDbfs{};
    std::array<bool, 16> clip{};
    bool alarmNoSignal = false;
    bool alarmBlack = false;
    bool alarmFreeze = false;
    bool alarmSilence = false;
    bool alarmClip = false;
    bool alarmFormat = false;
    // Wall-clock milliseconds since the Unix epoch when each alarm became active, 0 when it is not.
    std::array<std::int64_t, kAlarmCount> alarmSinceMs{};
    // TSL (§7): the label text, the border colour (text, else RH, else LH), and the three
    // tally fields as received. 0 off, 1 red, 2 green, 3 amber.
    std::string tslText;
    int tally = 0;
    int tslLh = 0;
    int tslRh = 0;
    int tslTextTally = 0;
};

struct OutputView
{
    int index = 1;
    std::string format;
    std::string layout;
    std::string backend = "cpu";
    std::string videoFlowId;
    std::string audioFlowId;
    std::string domainId;
    // The head's output flows exist: the writers of its senders that are on are open.
    bool flowsOpen = false;
    // IS-05 master_enable of the head's senders.
    bool videoEnabled = true;
    bool audioEnabled = true;
    std::uint64_t frames = 0;
    std::uint64_t late = 0;
    std::uint64_t missed = 0;
    double composeMs = 0;
    int audioFollow = 1;
    int audioChannels = 2;
};

class RuntimeModel
{
public:
    explicit RuntimeModel(Config const& config);

    // The video reader owns `video` and the no-signal, black, freeze, and format alarms;
    // the audio reader owns `audio`, the meters, and the silence and clip alarms.
    void setInputVideo(InputView const& view);
    void setInputAudio(InputView const& view);
    void setTally(int input, TallyUpdate const& update);
    void addLate(int input);
    void setOutput(OutputView view);
    void setPreview(int head, std::string jpeg);
    void setNmosUp(bool up);
    void setTimingTrusted(bool trusted);
    void setGpu(bool compiled, int devices);
    // A media thread has made another pass (its first one ends its start).
    void beat(std::string const& thread, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

    [[nodiscard]] std::vector<InputView> inputs() const;
    [[nodiscard]] std::vector<OutputView> outputs() const;
    [[nodiscard]] OutputView output(int index) const;
    [[nodiscard]] std::string preview(int head) const;
    [[nodiscard]] bool nmosUp() const;
    [[nodiscard]] bool timingTrusted() const;
    // True once the node was registered, until the process ends (/readyz, §8.3).
    [[nodiscard]] bool nmosWasUp() const;
    [[nodiscard]] bool cudaCompiled() const;
    [[nodiscard]] int cudaDevices() const;
    // A media thread that made no pass for 10 s, or "" (/livez, §8.3).
    [[nodiscard]] std::string stalledThread(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const;
    void setHeadLayout(int index, std::string layout);
    void setHeadFormat(int index, VideoFormat format);
    void setHeadAudio(int index, int follow, int channels);
    [[nodiscard]] std::string headLayout(int index) const;
    [[nodiscard]] VideoFormat headFormat(int index) const;
    [[nodiscard]] int headAudioFollow(int index) const;
    [[nodiscard]] int headAudioChannels(int index) const;

private:
    mutable std::mutex mutex_;
    std::vector<InputView> inputs_;
    std::vector<OutputView> outputs_;
    std::vector<VideoFormat> formats_;
    std::vector<std::string> previews_;
    bool nmosUp_ = false;
    bool nmosWasUp_ = false;
    bool timingTrusted_ = true;
    bool cudaCompiled_ = false;
    int cudaDevices_ = 0;
    std::map<std::string, std::chrono::steady_clock::time_point> beats_;
};
} // namespace mv
