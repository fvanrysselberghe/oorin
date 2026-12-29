#pragma once

#include "types.h"

#include <memory>
#include <string>

namespace oorin::stt {

struct SessionInfo {
  std::string id;
  Timestamp started_at;
  Timestamp ended_at;
};

class IBalloonSink {
public:
  virtual ~IBalloonSink() = default;

  virtual void on_session_start(const SessionInfo &session) = 0;
  virtual void on_balloon(const Balloon &balloon) = 0;
  virtual void on_session_end(const SessionInfo &session) = 0;
};

// Writes the complete output stream as newline-delimited JSON. Thread-safe.
class JsonlSink final : public IBalloonSink {
public:
  explicit JsonlSink(const std::string &path);
  ~JsonlSink() override;

  JsonlSink(const JsonlSink &) = delete;
  JsonlSink &operator=(const JsonlSink &) = delete;

  void on_session_start(const SessionInfo &session) override;
  void on_balloon(const Balloon &balloon) override;
  void on_session_end(const SessionInfo &session) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Publishes the same objects to the conversation server over loopback TCP,
// one JSON object per line. Keeps the latest state of every balloon and
// republishes it after a reconnect. Thread-safe.
class ConversationSink final : public IBalloonSink {
public:
  ConversationSink(std::string host, std::uint16_t port);
  ~ConversationSink() override;

  ConversationSink(const ConversationSink &) = delete;
  ConversationSink &operator=(const ConversationSink &) = delete;

  void on_session_start(const SessionInfo &session) override;
  void on_balloon(const Balloon &balloon) override;
  void on_session_end(const SessionInfo &session) override;

  // Waits up to timeout_ms for queued state to reach the server.
  void flush(int timeout_ms = 2000);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class MultiSink final : public IBalloonSink {
public:
  void add(std::shared_ptr<IBalloonSink> sink);

  void on_session_start(const SessionInfo &session) override;
  void on_balloon(const Balloon &balloon) override;
  void on_session_end(const SessionInfo &session) override;

private:
  std::vector<std::shared_ptr<IBalloonSink>> sinks_;
};

} // namespace oorin::stt
