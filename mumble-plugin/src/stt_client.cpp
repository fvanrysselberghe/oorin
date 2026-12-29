#include "stt_client.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace oorin::plugin {
namespace {

constexpr std::size_t kMaxSamples = 8192;
constexpr std::size_t kRingCapacity = 64;
constexpr std::size_t kMaxSilenceFramesPerGap = 48000u * 30u;

#if defined(_WIN32)
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;
using SockLen = int;
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;
using SockLen = socklen_t;
#endif

void ensure_network() {
#if defined(_WIN32)
    static const int initialized = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0 ? 0 : 1;
    }();
    (void)initialized;
#endif
}

void close_socket(NativeSocket socket) {
    if (socket == kInvalidSocket) {
        return;
    }
#if defined(_WIN32)
    closesocket(socket);
#else
    ::close(socket);
#endif
}

bool set_nodelay(NativeSocket socket) {
    int enabled = 1;
    return setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
                      reinterpret_cast<const char *>(&enabled),
                      sizeof(enabled)) == 0;
}

std::string read_environment(const char * name) {
#if defined(_WIN32)
    char * buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) != 0 || buffer == nullptr) {
        return {};
    }
    std::string value(buffer);
    free(buffer);
    return value;
#else
    const char * value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string json_escape(std::string_view value) {
    std::string result;
    result.reserve(value.size() + 8);
    for (char character : value) {
        switch (character) {
        case '"':
            result += "\\\"";
            break;
        case '\\':
            result += "\\\\";
            break;
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            result.push_back(character);
            break;
        }
    }
    return result;
}

void append_u16(std::vector<std::uint8_t> & out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void append_u32(std::vector<std::uint8_t> & out, std::uint32_t value) {
    for (int index = 0; index < 4; ++index) {
        out.push_back(static_cast<std::uint8_t>((value >> (index * 8)) & 0xffu));
    }
}

void append_u64(std::vector<std::uint8_t> & out, std::uint64_t value) {
    for (int index = 0; index < 8; ++index) {
        out.push_back(static_cast<std::uint8_t>((value >> (index * 8)) & 0xffu));
    }
}

std::vector<std::uint8_t> frame(std::uint8_t type,
                                const std::vector<std::uint8_t> & payload) {
    std::vector<std::uint8_t> out;
    out.reserve(12 + payload.size());
    out.push_back('O');
    out.push_back('R');
    out.push_back('S');
    out.push_back('T');
    append_u16(out, 1);
    out.push_back(type);
    out.push_back(0);
    append_u32(out, static_cast<std::uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

std::vector<std::uint8_t> json_frame(std::uint8_t type,
                                     const std::string & text) {
    return frame(type, std::vector<std::uint8_t>(text.begin(), text.end()));
}

struct Packet {
    std::uint32_t user_id = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t channel_count = 1;
    std::uint32_t sample_count = 0;
    std::array<float, kMaxSamples> samples{};
};

} // namespace

struct SttClient::Impl {
    struct Stream {
        std::uint32_t id = 0;
        std::uint64_t next_frame = 0;
        std::int64_t last_arrival_ms = 0;
        std::uint32_t sample_rate = 0;
        std::uint16_t channel_count = 1;
    };

    Impl() {
        const std::string enabled_value = read_environment("OORIN_STT_ENABLED");
        if (!enabled_value.empty()) {
            enabled = !(enabled_value == "0" || enabled_value == "false" ||
                        enabled_value == "off" || enabled_value == "no");
        }

        std::string endpoint = "127.0.0.1:8767";
        const std::string configured_endpoint =
            read_environment("OORIN_STT_ENDPOINT");
        if (!configured_endpoint.empty()) {
            endpoint = configured_endpoint;
        }
        const auto separator = endpoint.rfind(':');
        if (separator == std::string::npos) {
            enabled = false;
            log_line("OORIN_STT_ENDPOINT must be host:port; STT disabled");
            return;
        }
        host = endpoint.substr(0, separator);
        try {
            const int port_value = std::stoi(endpoint.substr(separator + 1));
            if (port_value <= 0 || port_value > 65535) {
                throw std::out_of_range("port");
            }
            port = static_cast<std::uint16_t>(port_value);
        } catch (const std::exception &) {
            enabled = false;
            log_line("invalid OORIN_STT_ENDPOINT port; STT disabled");
        }
    }

    ~Impl() { stop(); }

    void set_log(std::function<void(const std::string &)> value) {
        const std::lock_guard<std::mutex> lock(log_mutex);
        log = std::move(value);
    }

    void log_line(const std::string & message) {
        std::function<void(const std::string &)> callback;
        {
            const std::lock_guard<std::mutex> lock(log_mutex);
            callback = log;
        }
        if (callback) {
            callback(message);
        } else {
            std::fprintf(stderr, "Oorin STT: %s\n", message.c_str());
        }
    }

    void start() {
        if (!enabled) {
            log_line("STT transport disabled");
            return;
        }
        if (running.exchange(true)) {
            return;
        }
        worker = std::thread([this] { run(); });
    }

    void stop() {
        if (!running.exchange(false)) {
            return;
        }
        wake.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
    }

    void push(const float * samples, std::uint32_t sample_count,
              std::uint16_t channel_count, std::uint32_t sample_rate,
              bool is_speech, std::uint32_t user_id) noexcept {
        if (!enabled || !is_speech || samples == nullptr || sample_rate == 0 ||
            channel_count == 0) {
            return;
        }
        const std::uint64_t total =
            static_cast<std::uint64_t>(sample_count) * channel_count;
        if (total == 0 || total > kMaxSamples) {
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        const std::uint64_t write_position =
            write.load(std::memory_order_relaxed);
        const std::uint64_t read_position =
            read.load(std::memory_order_acquire);
        if (write_position - read_position >= kRingCapacity) {
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        Packet & packet = ring[write_position % kRingCapacity];
        packet.user_id = user_id;
        packet.sample_rate = sample_rate;
        packet.channel_count = channel_count;
        packet.sample_count = static_cast<std::uint32_t>(total);
        std::copy(samples, samples + total, packet.samples.begin());
        write.store(write_position + 1, std::memory_order_release);
        captured.fetch_add(1, std::memory_order_relaxed);
        wake.notify_one();
    }

    bool pop(Packet & packet) {
        const std::uint64_t read_position = read.load(std::memory_order_relaxed);
        if (read_position == write.load(std::memory_order_acquire)) {
            return false;
        }
        packet = ring[read_position % kRingCapacity];
        read.store(read_position + 1, std::memory_order_release);
        return true;
    }

    void set_user_name(std::uint32_t user_id, std::string name) {
        const std::lock_guard<std::mutex> lock(names_mutex);
        names[user_id] = std::move(name);
    }

    std::string user_name(std::uint32_t user_id) {
        const std::lock_guard<std::mutex> lock(names_mutex);
        const auto iterator = names.find(user_id);
        if (iterator != names.end()) {
            return iterator->second;
        }
        return "User " + std::to_string(user_id);
    }

    bool connect() {
        ensure_network();
        if (socket_ != kInvalidSocket) {
            close_socket(socket_);
            socket_ = kInvalidSocket;
        }

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        addrinfo * results = nullptr;
        const std::string service = std::to_string(port);
        if (getaddrinfo(host.c_str(), service.c_str(), &hints, &results) != 0) {
            return false;
        }

        NativeSocket connected = kInvalidSocket;
        for (addrinfo * entry = results; entry != nullptr; entry = entry->ai_next) {
            NativeSocket candidate =
                ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
            if (candidate == kInvalidSocket) {
                continue;
            }
            if (::connect(candidate, entry->ai_addr,
                          static_cast<SockLen>(entry->ai_addrlen)) == 0) {
                connected = candidate;
                break;
            }
            close_socket(candidate);
        }
        freeaddrinfo(results);

        if (connected == kInvalidSocket) {
            return false;
        }
        socket_ = connected;
        set_nodelay(socket_);
        reconnects.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    bool send_bytes(const void * data, std::size_t size) {
        if (socket_ == kInvalidSocket) {
            return false;
        }
        const auto * bytes = static_cast<const char *>(data);
        std::size_t offset = 0;
        while (offset < size) {
            int written = 0;
#if defined(_WIN32)
            written = ::send(socket_, bytes + offset,
                             static_cast<int>(size - offset), 0);
#else
            written = static_cast<int>(::send(socket_, bytes + offset,
                                              size - offset,
#ifdef MSG_NOSIGNAL
                                              MSG_NOSIGNAL
#else
                                              0
#endif
                                              ));
#endif
            if (written <= 0) {
                return false;
            }
            offset += static_cast<std::size_t>(written);
        }
        return true;
    }

    bool send_frame(const std::vector<std::uint8_t> & value) {
        if (!send_bytes(value.data(), value.size())) {
            log_line("STT transport write failed");
            close_socket(socket_);
            socket_ = kInvalidSocket;
            return false;
        }
        return true;
    }

    void send_hello() {
        send_frame(json_frame(
            1, R"({"type":"hello","protocol":"orst/1","client":"mumble-plugin","client_version":"0.1.0"})"));
    }

    void send_stream_start(const Stream & stream, std::uint32_t user_id,
                           std::int64_t start_time_ms) {
        const std::string speaker_id = "mumble:" + std::to_string(user_id);
        const std::string name = json_escape(user_name(user_id));
        const std::string text =
            R"({"type":"stream_start","stream_id":)" +
            std::to_string(stream.id) + R"(,"speaker":{"id":")" + speaker_id +
            R"(","name":")" + name + R"("},"format":{"sample_rate":)" +
            std::to_string(stream.sample_rate) + R"(,"channels":)" +
            std::to_string(stream.channel_count) +
            R"(,"sample_format":"f32"},"start_time_ms":)" +
            std::to_string(start_time_ms) + "}";
        send_frame(json_frame(2, text));
    }

    void send_stream_end(const Stream & stream) {
        const std::string text =
            R"({"type":"stream_end","stream_id":)" + std::to_string(stream.id) +
            R"(,"end_time_ms":)" + std::to_string(now_ms()) + "}";
        send_frame(json_frame(4, text));
    }

    void send_bye() {
        send_frame(json_frame(5, R"({"type":"bye"})"));
    }

    bool send_audio(const Stream & stream, const Packet & packet,
                    std::uint64_t first_frame) {
        std::vector<std::uint8_t> payload;
        payload.reserve(16 + packet.sample_count * sizeof(float));
        append_u32(payload, stream.id);
        append_u64(payload, first_frame);
        append_u32(payload, packet.sample_count /
                                static_cast<std::uint32_t>(packet.channel_count));
        const auto * bytes =
            reinterpret_cast<const std::uint8_t *>(packet.samples.data());
        payload.insert(payload.end(), bytes,
                       bytes + packet.sample_count * sizeof(float));
        return send_frame(frame(3, payload));
    }

    void send_silence(const Stream & stream, std::uint64_t & next_frame,
                      std::int64_t frames) {
        frames = std::min<std::int64_t>(frames, kMaxSilenceFramesPerGap);
        std::vector<float> silence;
        while (frames > 0) {
            const std::int64_t chunk =
                std::min<std::int64_t>(frames, 480);
            silence.assign(static_cast<std::size_t>(chunk) *
                               stream.channel_count,
                           0.0f);
            Packet packet;
            packet.sample_rate = stream.sample_rate;
            packet.channel_count = stream.channel_count;
            packet.sample_count = static_cast<std::uint32_t>(
                chunk * stream.channel_count);
            std::copy(silence.begin(), silence.end(), packet.samples.begin());
            if (!send_audio(stream, packet, next_frame)) {
                return;
            }
            next_frame += static_cast<std::uint64_t>(chunk);
            frames -= chunk;
        }
    }

    void process(const Packet & packet) {
        const std::uint64_t frames =
            packet.sample_count / std::max<std::uint16_t>(1, packet.channel_count);
        if (frames == 0) {
            return;
        }
        const std::int64_t duration_ms = static_cast<std::int64_t>(
            frames * 1000 / std::max<std::uint32_t>(1, packet.sample_rate));
        const std::int64_t arrival = now_ms();

        auto iterator = streams.find(packet.user_id);
        if (iterator == streams.end() ||
            iterator->second.sample_rate != packet.sample_rate ||
            iterator->second.channel_count != packet.channel_count) {
            if (iterator != streams.end()) {
                send_stream_end(iterator->second);
                streams.erase(iterator);
            }
            Stream stream;
            stream.id = next_stream_id++;
            stream.sample_rate = packet.sample_rate;
            stream.channel_count = packet.channel_count;
            stream.next_frame = 0;
            stream.last_arrival_ms = arrival;
            iterator = streams.emplace(packet.user_id, stream).first;
            send_stream_start(iterator->second, packet.user_id,
                              arrival - duration_ms);
            if (socket_ == kInvalidSocket) {
                return;
            }
        }

        Stream & stream = iterator->second;
        const std::int64_t gap_ms =
            arrival - stream.last_arrival_ms - duration_ms;
        if (gap_ms > 100) {
            const std::int64_t gap_frames =
                gap_ms * static_cast<std::int64_t>(stream.sample_rate) / 1000;
            send_silence(stream, stream.next_frame, gap_frames);
        }

        if (send_audio(stream, packet, stream.next_frame)) {
            stream.next_frame += frames;
            stream.last_arrival_ms = arrival;
            sent.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void run() {
        log_line("STT transport starting for " + host + ":" +
                 std::to_string(port));
        while (running.load(std::memory_order_acquire)) {
            if (socket_ == kInvalidSocket) {
                if (!connect()) {
                    std::unique_lock<std::mutex> lock(wake_mutex);
                    wake.wait_for(lock, std::chrono::milliseconds(500));
                    continue;
                }
                log_line("STT transport connected to " + host + ":" +
                         std::to_string(port));
                send_hello();
                streams.clear();
            }

            Packet packet;
            if (!pop(packet)) {
                std::unique_lock<std::mutex> lock(wake_mutex);
                wake.wait_for(lock, std::chrono::milliseconds(100));
                continue;
            }
            process(packet);
        }

        if (socket_ != kInvalidSocket) {
            for (auto & entry : streams) {
                send_stream_end(entry.second);
            }
            streams.clear();
            send_bye();
            close_socket(socket_);
            socket_ = kInvalidSocket;
        }
        log_line("STT transport stopped");
    }

    std::function<void(const std::string &)> log;
    std::mutex log_mutex;

    bool enabled = true;
    std::string host = "127.0.0.1";
    std::uint16_t port = 8767;

    std::atomic<bool> running{false};
    std::thread worker;

    std::array<Packet, kRingCapacity> ring{};
    std::atomic<std::uint64_t> write{0};
    std::atomic<std::uint64_t> read{0};
    std::mutex wake_mutex;
    std::condition_variable wake;

    std::atomic<std::uint64_t> captured{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> sent{0};
    std::atomic<std::uint64_t> reconnects{0};

    std::mutex names_mutex;
    std::unordered_map<std::uint32_t, std::string> names;

    NativeSocket socket_ = kInvalidSocket;
    std::unordered_map<std::uint32_t, Stream> streams;
    std::uint32_t next_stream_id = 1;
};

SttClient::SttClient() : impl_(std::make_unique<Impl>()) {}

SttClient::~SttClient() = default;

void SttClient::set_log(std::function<void(const std::string &)> log) {
    impl_->set_log(std::move(log));
}

void SttClient::start() { impl_->start(); }

void SttClient::stop() { impl_->stop(); }

void SttClient::push(const float * samples, std::uint32_t sample_count,
                     std::uint16_t channel_count, std::uint32_t sample_rate,
                     bool is_speech, std::uint32_t user_id) noexcept {
    impl_->push(samples, sample_count, channel_count, sample_rate, is_speech,
                user_id);
}

void SttClient::set_user_name(std::uint32_t user_id, std::string name) {
    impl_->set_user_name(user_id, std::move(name));
}

SttClient::Statistics SttClient::statistics() const noexcept {
    return Statistics{
        impl_->captured.load(std::memory_order_relaxed),
        impl_->dropped.load(std::memory_order_relaxed),
        impl_->sent.load(std::memory_order_relaxed),
        impl_->reconnects.load(std::memory_order_relaxed),
    };
}

} // namespace oorin::plugin
