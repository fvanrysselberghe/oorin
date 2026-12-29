#include "ingest_server.h"

#include "log.h"
#include "protocol.h"
#include "socket.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace oorin::stt {
namespace {

class Connection {
public:
  Connection(Engine &engine, Socket socket, std::uint64_t id)
      : engine_(engine), socket_(std::move(socket)), id_(id) {}

  ~Connection() { stop(); }

  void start() {
    thread_ = std::thread([this] { run(); });
  }

  void stop() {
    if (stopping_.exchange(true)) {
      if (thread_.joinable()) {
        thread_.join();
      }
      return;
    }
    socket_.shutdown_both();
    socket_.close();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  void join() {
    if (thread_.joinable()) {
      thread_.join();
    }
  }

private:
  void run() {
    Logger::instance().info("ingest connection " + std::to_string(id_) +
                            " accepted");
    FrameReader reader;
    std::vector<std::uint8_t> buffer(8192);
    bool bye = false;

    while (!stopping_.load(std::memory_order_relaxed)) {
      std::string error;
      const int received =
          socket_.recv_some(buffer.data(), buffer.size(), error);
      if (received == 0) {
        break;
      }
      if (received < 0) {
        if (!stopping_.load(std::memory_order_relaxed)) {
          Logger::instance().warn("ingest connection " + std::to_string(id_) +
                                  ": " + error);
        }
        break;
      }
      reader.append(buffer.data(), static_cast<std::size_t>(received));
      if (reader.failed()) {
        send_error(reader.error());
        break;
      }

      Frame frame;
      while (reader.next(frame)) {
        if (!handle(frame)) {
          bye = true;
          break;
        }
      }
      if (bye || reader.failed()) {
        break;
      }
    }

    for (const auto &entry : streams_) {
      try {
        engine_.end_stream(entry.second);
      } catch (const std::exception &exception) {
        Logger::instance().warn("ingest cleanup: " +
                                std::string(exception.what()));
      }
    }
    streams_.clear();
    Logger::instance().info("ingest connection " + std::to_string(id_) +
                            " closed");
  }

  bool handle(const Frame &frame) {
    switch (frame.type) {
    case FrameType::hello:
      return handle_hello(frame.payload);
    case FrameType::stream_start:
      return handle_stream_start(frame.payload);
    case FrameType::audio:
      return handle_audio(frame.payload);
    case FrameType::stream_end:
      return handle_stream_end(frame.payload);
    case FrameType::bye:
      send_frame(FrameType::ack, make_ack("bye"));
      return false;
    case FrameType::ack:
    case FrameType::error:
      return true;
    }
    return true;
  }

  bool handle_hello(const std::vector<std::uint8_t> &payload) {
    HelloMessage message;
    std::string error;
    if (!parse_hello(payload, message, error)) {
      send_error(error);
      return false;
    }
    hello_received_ = true;
    Logger::instance().info("ingest connection " + std::to_string(id_) +
                            " hello from " + message.client);
    send_frame(FrameType::ack, make_ack("hello"));
    return true;
  }

  bool handle_stream_start(const std::vector<std::uint8_t> &payload) {
    if (!hello_received_) {
      send_error("hello must be sent before stream_start");
      return false;
    }
    StreamStartMessage message;
    std::string error;
    if (!parse_stream_start(payload, message, error)) {
      send_error(error);
      return true;
    }
    if (streams_.find(message.stream_id) != streams_.end()) {
      send_error("duplicate stream_id " + std::to_string(message.stream_id));
      return true;
    }

    StreamInfo info;
    info.key =
        "c" + std::to_string(id_) + "-" + std::to_string(message.stream_id);
    info.speaker = std::move(message.speaker);
    info.format = message.format;
    info.start_time = message.start_time;

    try {
      engine_.start_stream(info);
    } catch (const std::exception &exception) {
      send_error(exception.what());
      return true;
    }
    streams_.emplace(message.stream_id, info.key);
    channels_.emplace(message.stream_id, message.format.channels);
    send_frame(FrameType::ack, make_ack("stream_start"));
    return true;
  }

  bool handle_audio(const std::vector<std::uint8_t> &payload) {
    if (payload.size() < 4) {
      send_error("audio payload is too short");
      return true;
    }
    const std::uint32_t stream_id =
        static_cast<std::uint32_t>(payload[0]) |
        (static_cast<std::uint32_t>(payload[1]) << 8) |
        (static_cast<std::uint32_t>(payload[2]) << 16) |
        (static_cast<std::uint32_t>(payload[3]) << 24);
    const auto stream = streams_.find(stream_id);
    if (stream == streams_.end()) {
      send_error("audio for unknown stream_id " + std::to_string(stream_id));
      return true;
    }
    const auto channel = channels_.find(stream_id);
    if (channel == channels_.end()) {
      send_error("audio for a stream without a known format");
      return true;
    }

    AudioChunkMessage message;
    std::string error;
    if (!parse_audio(payload, channel->second, message, error)) {
      send_error(error);
      return true;
    }

    try {
      engine_.push_audio(stream->second, std::move(message.samples),
                         static_cast<std::int64_t>(message.first_frame));
    } catch (const std::exception &exception) {
      send_error(exception.what());
      const std::string key = stream->second;
      streams_.erase(stream);
      channels_.erase(stream_id);
      try {
        engine_.end_stream(key);
      } catch (const std::exception &) {
      }
    }
    return true;
  }

  bool handle_stream_end(const std::vector<std::uint8_t> &payload) {
    StreamEndMessage message;
    std::string error;
    if (!parse_stream_end(payload, message, error)) {
      send_error(error);
      return true;
    }
    const auto stream = streams_.find(message.stream_id);
    if (stream == streams_.end()) {
      send_error("stream_end for unknown stream_id " +
                 std::to_string(message.stream_id));
      return true;
    }
    const std::string key = stream->second;
    streams_.erase(stream);
    channels_.erase(message.stream_id);
    try {
      engine_.end_stream(key);
    } catch (const std::exception &exception) {
      send_error(exception.what());
      return true;
    }
    send_frame(FrameType::ack, make_ack("stream_end"));
    return true;
  }

  void send_error(const std::string &message) {
    Logger::instance().warn("ingest connection " + std::to_string(id_) + ": " +
                            message);
    send_frame(FrameType::error, make_error(message));
  }

  void send_frame(FrameType type, const std::vector<std::uint8_t> &payload) {
    const auto frame = encode_frame(type, payload);
    std::string error;
    if (!socket_.send_all(frame.data(), frame.size(), error)) {
      Logger::instance().warn("ingest connection " + std::to_string(id_) +
                              " write failed: " + error);
    }
  }

  Engine &engine_;
  Socket socket_;
  std::uint64_t id_ = 0;
  std::thread thread_;
  std::atomic<bool> stopping_{false};
  bool hello_received_ = false;
  std::map<std::uint32_t, std::string> streams_;
  std::map<std::uint32_t, int> channels_;
};

} // namespace

struct IngestServer::Impl {
  Impl(Engine &engine_value, std::string host_value, std::uint16_t port_value)
      : engine(engine_value), host(std::move(host_value)), port(port_value) {}

  ~Impl() { stop(); }

  void start() {
    if (running) {
      return;
    }
    std::string error;
    listener = Socket::listen_tcp(host, port, error);
    if (!listener.valid()) {
      throw std::runtime_error(error);
    }
    running = true;
    accept_thread = std::thread([this] { accept_loop(); });
    Logger::instance().info("ingest listening on " + host + ":" +
                            std::to_string(listener.local_port()));
  }

  void stop() {
    if (!running.exchange(false)) {
      if (accept_thread.joinable()) {
        accept_thread.join();
      }
      return;
    }
    listener.close();
    if (accept_thread.joinable()) {
      accept_thread.join();
    }

    std::vector<std::unique_ptr<Connection>> local;
    {
      const std::lock_guard<std::mutex> lock(mutex);
      local.swap(connections);
    }
    for (const auto &connection : local) {
      connection->stop();
    }
  }

  void accept_loop() {
    while (running.load()) {
      bool timed_out = false;
      std::string error;
      Socket socket = listener.accept_one(200, timed_out, error);
      if (!socket.valid()) {
        if (!timed_out && running.load()) {
          Logger::instance().warn("ingest accept failed: " + error);
        }
        continue;
      }
      const std::uint64_t id = ++next_id;
      auto connection =
          std::make_unique<Connection>(engine, std::move(socket), id);
      connection->start();
      const std::lock_guard<std::mutex> lock(mutex);
      connections.push_back(std::move(connection));
    }
  }

  Engine &engine;
  std::string host;
  std::uint16_t port = 0;
  Socket listener;
  std::thread accept_thread;
  std::atomic<bool> running{false};
  std::uint64_t next_id = 0;
  std::mutex mutex;
  std::vector<std::unique_ptr<Connection>> connections;
};

IngestServer::IngestServer(Engine &engine, std::string host, std::uint16_t port)
    : impl_(std::make_unique<Impl>(engine, std::move(host), port)) {}

IngestServer::~IngestServer() = default;

void IngestServer::start() { impl_->start(); }

void IngestServer::stop() { impl_->stop(); }

std::uint16_t IngestServer::port() const {
  return impl_->listener.local_port();
}

} // namespace oorin::stt
