#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace oorin::plugin {

// Non-blocking bridge from Mumble's audio thread to the STT engine.
//
// The audio callback only copies a packet into a fixed single-producer ring.
// A sender thread owns the socket, fills silence gaps, and writes the ORST/1
// frames. The class never allocates or blocks on the audio thread.
class SttClient {
public:
    struct Statistics {
        std::uint64_t captured = 0;
        std::uint64_t dropped = 0;
        std::uint64_t sent = 0;
        std::uint64_t reconnects = 0;
    };

    SttClient();
    ~SttClient();

    SttClient(const SttClient &) = delete;
    SttClient & operator=(const SttClient &) = delete;

    void set_log(std::function<void(const std::string &)> log);

    void start();
    void stop();

    void push(const float * samples, std::uint32_t sample_count,
              std::uint16_t channel_count, std::uint32_t sample_rate,
              bool is_speech, std::uint32_t user_id) noexcept;

    void set_user_name(std::uint32_t user_id, std::string name);

    Statistics statistics() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace oorin::plugin
