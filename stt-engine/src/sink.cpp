#include "sink.h"

#include "json.h"
#include "log.h"
#include "socket.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace oorin::stt {
namespace {

using nlohmann::json;

json start_message(const SessionInfo &session) {
  json value = json::object();
  value["type"] = "session_start";
  value["session_id"] = session.id;
  value["started_at"] = format_iso8601(session.started_at);
  return value;
}

json end_message(const SessionInfo &session) {
  json value = json::object();
  value["type"] = "session_end";
  value["session_id"] = session.id;
  value["ended_at"] = format_iso8601(session.ended_at);
  return value;
}

json balloon_message(const Balloon &balloon) {
  json value = json::object();
  value["type"] = "balloon";
  value["balloon"] = balloon_json(balloon);
  return value;
}

} // namespace

struct JsonlSink::Impl {
  explicit Impl(const std::string &path)
      : output(path, std::ios::out | std::ios::trunc) {
    if (!output) {
      throw std::runtime_error("cannot open JSONL output: " + path);
    }
  }

  void write(const json &value) {
    const std::lock_guard<std::mutex> lock(mutex);
    output << dump_json(value) << '\n';
    output.flush();
    if (!output) {
      throw std::runtime_error("failed to write JSONL output");
    }
  }

  std::ofstream output;
  std::mutex mutex;
};

JsonlSink::JsonlSink(const std::string &path)
    : impl_(std::make_unique<Impl>(path)) {}

JsonlSink::~JsonlSink() = default;

void JsonlSink::on_session_start(const SessionInfo &session) {
  impl_->write(start_message(session));
}

void JsonlSink::on_balloon(const Balloon &balloon) {
  impl_->write(balloon_message(balloon));
}

void JsonlSink::on_session_end(const SessionInfo &session) {
  impl_->write(end_message(session));
}

struct ConversationSink::Impl {
  Impl(std::string host_value, std::uint16_t port_value)
      : host(std::move(host_value)), port(port_value) {
    worker = std::thread([this] { run(); });
  }

  ~Impl() {
    {
      const std::lock_guard<std::mutex> lock(mutex);
      stop = true;
    }
    wake.notify_all();
    if (worker.joinable()) {
      worker.join();
    }
    socket.close();
  }

  void on_session_start(const SessionInfo &value) {
    const std::lock_guard<std::mutex> lock(mutex);
    session = value;
    started = true;
    session_sent = false;
    wake.notify_all();
  }

  void on_balloon(const Balloon &balloon) {
    const std::lock_guard<std::mutex> lock(mutex);
    if (latest.find(balloon.id) == latest.end()) {
      first_seen[balloon.id] = balloon;
    }
    latest[balloon.id] = balloon;
    dirty.insert(balloon.id);
    wake.notify_all();
  }

  void on_session_end(const SessionInfo &value) {
    const std::lock_guard<std::mutex> lock(mutex);
    session = value;
    ended = true;
    wake.notify_all();
  }

  void flush(int timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex);
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    wake.wait_until(lock, deadline, [this] {
      if (!dirty.empty()) {
        return false;
      }
      if (ended) {
        return ended_sent;
      }
      return connected || !started;
    });
  }

  void run() {
    std::unique_lock<std::mutex> lock(mutex);
    while (!stop) {
      if (!started) {
        wake.wait_for(lock, std::chrono::milliseconds(100));
        continue;
      }

      if (!socket.valid()) {
        lock.unlock();
        std::string error;
        Socket candidate = Socket::connect_tcp(host, port, error);
        lock.lock();
        if (!candidate.valid()) {
          if (stop) {
            break;
          }
          if (error != last_connect_error) {
            Logger::instance().warn("conversation sink cannot connect to " +
                                    host + ":" + std::to_string(port) + ": " +
                                    error);
            last_connect_error = error;
          }
          wake.wait_for(lock, std::chrono::seconds(1));
          continue;
        }
        socket = std::move(candidate);
        connected = true;
        session_sent = false;
        first_sent.clear();
        last_connect_error.clear();
        Logger::instance().info("conversation sink connected to " + host + ":" +
                                std::to_string(port));
      }

      if (!session_sent) {
        const SessionInfo current_session = session;
        lock.unlock();
        const bool sent = send_line(start_message(current_session));
        lock.lock();
        if (!sent) {
          socket.close();
          connected = false;
          continue;
        }
        session_sent = true;
        // Re-send the full state after a reconnect.
        for (const auto &entry : latest) {
          dirty.insert(entry.first);
        }
      }

      if (dirty.empty()) {
        if (ended) {
          const SessionInfo current_session = session;
          lock.unlock();
          const bool sent = send_line(end_message(current_session));
          lock.lock();
          if (sent) {
            ended_sent = true;
            connected = false;
            socket.close();
            wake.notify_all();
            break;
          }
          socket.close();
          connected = false;
          continue;
        }
        wake.wait_for(lock, std::chrono::milliseconds(100));
        continue;
      }

      const std::set<std::string> batch = dirty;
      std::vector<Balloon> balloons;
      balloons.reserve(batch.size() * 2);
      for (const auto &id : batch) {
        const auto latest_iterator = latest.find(id);
        const auto first_iterator = first_seen.find(id);
        if (first_iterator != first_seen.end() &&
            first_sent.find(id) == first_sent.end()) {
          balloons.push_back(first_iterator->second);
        }
        if (latest_iterator != latest.end()) {
          if (first_iterator == first_seen.end() ||
              first_iterator->second.revision !=
                  latest_iterator->second.revision ||
              first_iterator->second.text != latest_iterator->second.text ||
              first_iterator->second.final != latest_iterator->second.final) {
            balloons.push_back(latest_iterator->second);
          }
        }
      }
      lock.unlock();

      bool sent_all = true;
      for (const Balloon &balloon : balloons) {
        if (!send_line(balloon_message(balloon))) {
          sent_all = false;
          break;
        }
      }

      lock.lock();
      if (sent_all) {
        for (const auto &id : batch) {
          dirty.erase(id);
          first_sent.insert(id);
        }
        wake.notify_all();
      } else {
        socket.close();
        connected = false;
        for (const auto &id : batch) {
          dirty.insert(id);
        }
      }
    }
    socket.close();
  }

  bool send_line(const json &value) {
    const std::string line = dump_json(value) + "\n";
    std::string error;
    if (!socket.send_all(line.data(), line.size(), error)) {
      Logger::instance().warn("conversation sink write failed: " + error);
      return false;
    }
    return true;
  }

  std::string host;
  std::uint16_t port = 0;

  std::mutex mutex;
  std::condition_variable wake;
  std::thread worker;
  bool stop = false;
  bool started = false;
  bool ended = false;
  bool ended_sent = false;
  bool connected = false;
  bool session_sent = false;

  SessionInfo session;
  std::map<std::string, Balloon> latest;
  std::map<std::string, Balloon> first_seen;
  std::set<std::string> first_sent;
  std::set<std::string> dirty;
  Socket socket;
  std::string last_connect_error;
};

ConversationSink::ConversationSink(std::string host, std::uint16_t port)
    : impl_(std::make_unique<Impl>(std::move(host), port)) {}

ConversationSink::~ConversationSink() = default;

void ConversationSink::on_session_start(const SessionInfo &session) {
  impl_->on_session_start(session);
}

void ConversationSink::on_balloon(const Balloon &balloon) {
  impl_->on_balloon(balloon);
}

void ConversationSink::on_session_end(const SessionInfo &session) {
  impl_->on_session_end(session);
}

void ConversationSink::flush(int timeout_ms) { impl_->flush(timeout_ms); }

void MultiSink::add(std::shared_ptr<IBalloonSink> sink) {
  if (sink) {
    sinks_.push_back(std::move(sink));
  }
}

void MultiSink::on_session_start(const SessionInfo &session) {
  for (const auto &sink : sinks_) {
    sink->on_session_start(session);
  }
}

void MultiSink::on_balloon(const Balloon &balloon) {
  for (const auto &sink : sinks_) {
    sink->on_balloon(balloon);
  }
}

void MultiSink::on_session_end(const SessionInfo &session) {
  for (const auto &sink : sinks_) {
    sink->on_session_end(session);
  }
}

} // namespace oorin::stt
