#pragma once

#include "sink.h"
#include "types.h"

#include <memory>
#include <string>

namespace oorin::stt {

// Serializes sink calls and orders balloon openings.
//
// The first time a balloon id is seen it is held in a pending set. Every
// hold_ms the pending set is sorted by (first_word, silence_before, id) and
// emitted. Updates to an already-emitted balloon pass straight through. With
// hold_ms == 0 the caller is expected to call flush() at deterministic points.
class OrderedOutput {
public:
  OrderedOutput(std::shared_ptr<IBalloonSink> sink, int hold_ms);
  ~OrderedOutput();

  OrderedOutput(const OrderedOutput &) = delete;
  OrderedOutput &operator=(const OrderedOutput &) = delete;

  void session_start(const SessionInfo &session);
  void publish(const Balloon &balloon);
  void session_end(const SessionInfo &session);

  // Emits pending openings now and waits for the sink calls to finish.
  void flush();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace oorin::stt
