#pragma once

#include "engine.h"

#include <cstdint>
#include <memory>
#include <string>

namespace oorin::stt {

// Loopback TCP server for the Mumble plugin. One connection per plugin
// instance; all streams of a connection are finished when it closes.
class IngestServer {
public:
  IngestServer(Engine &engine, std::string host, std::uint16_t port);
  ~IngestServer();

  IngestServer(const IngestServer &) = delete;
  IngestServer &operator=(const IngestServer &) = delete;

  void start();
  void stop();

  // Actual bound port; useful when port 0 was requested by a test.
  std::uint16_t port() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace oorin::stt
