#include "ordered_output.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace oorin::stt {

struct OrderedOutput::Impl {
  std::shared_ptr<IBalloonSink> sink;
  int hold_ms = 0;

  std::mutex mutex;
  std::condition_variable wake;
  std::thread worker;
  bool stop = false;
  bool ended = false;

  struct Pending {
    Balloon first;
    Balloon latest;
  };
  std::map<std::string, Pending> pending;
  std::set<std::string> opened;
  SessionInfo session;

  explicit Impl(std::shared_ptr<IBalloonSink> value, int hold)
      : sink(std::move(value)), hold_ms(hold) {
    if (hold_ms > 0) {
      worker = std::thread([this] { run(); });
    }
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
    flush();
  }

  void run() {
    std::unique_lock<std::mutex> lock(mutex);
    while (!stop) {
      wake.wait_for(lock, std::chrono::milliseconds(hold_ms));
      if (stop) {
        break;
      }
      lock.unlock();
      flush();
      lock.lock();
    }
  }

  void session_start(const SessionInfo &value) {
    const std::lock_guard<std::mutex> lock(mutex);
    session = value;
    if (sink) {
      sink->on_session_start(session);
    }
  }

  void publish(const Balloon &balloon) {
    const std::lock_guard<std::mutex> lock(mutex);
    if (ended) {
      return;
    }
    if (opened.find(balloon.id) == opened.end()) {
      const auto iterator = pending.find(balloon.id);
      if (iterator == pending.end()) {
        pending.emplace(balloon.id, Pending{balloon, balloon});
      } else {
        iterator->second.latest = balloon;
      }
      wake.notify_one();
      return;
    }
    if (sink) {
      sink->on_balloon(balloon);
    }
  }

  void flush() {
    const std::lock_guard<std::mutex> lock(mutex);
    if (pending.empty()) {
      return;
    }
    std::vector<Pending> ordered;
    ordered.reserve(pending.size());
    for (const auto &entry : pending) {
      ordered.push_back(entry.second);
    }
    std::sort(
        ordered.begin(), ordered.end(),
        [](const Pending &left, const Pending &right) {
          if (left.first.first_word != right.first.first_word) {
            return left.first.first_word < right.first.first_word;
          }
          if (left.first.silence_before_ms != right.first.silence_before_ms) {
            return left.first.silence_before_ms < right.first.silence_before_ms;
          }
          return left.first.id < right.first.id;
        });
    // Emit every opening before any coalesced update so the opening order
    // is exactly the sort order above.
    for (const Pending &entry : ordered) {
      opened.insert(entry.first.id);
      if (sink) {
        sink->on_balloon(entry.first);
      }
    }
    for (const Pending &entry : ordered) {
      if (sink && (entry.latest.revision != entry.first.revision ||
                   entry.latest.text != entry.first.text ||
                   entry.latest.final != entry.first.final)) {
        sink->on_balloon(entry.latest);
      }
    }
    pending.clear();
  }

  void session_end(const SessionInfo &value) {
    flush();
    const std::lock_guard<std::mutex> lock(mutex);
    session = value;
    ended = true;
    if (sink) {
      sink->on_session_end(session);
    }
  }
};

OrderedOutput::OrderedOutput(std::shared_ptr<IBalloonSink> sink, int hold_ms)
    : impl_(std::make_unique<Impl>(std::move(sink), hold_ms)) {}

OrderedOutput::~OrderedOutput() = default;

void OrderedOutput::session_start(const SessionInfo &session) {
  impl_->session_start(session);
}

void OrderedOutput::publish(const Balloon &balloon) { impl_->publish(balloon); }

void OrderedOutput::session_end(const SessionInfo &session) {
  impl_->session_end(session);
}

void OrderedOutput::flush() { impl_->flush(); }

} // namespace oorin::stt
