#include "json.h"
#include "sink.h"
#include "socket.h"

#include "test_helpers.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oorin::stt {
namespace {

using nlohmann::json;

Balloon sample_balloon(std::string id, std::string text, bool final,
                       std::uint64_t revision = 1) {
  Balloon balloon;
  balloon.id = std::move(id);
  balloon.speaker = Speaker{"alice", "Alice"};
  balloon.first_word.unix_ms = 1767225601234;
  balloon.text = std::move(text);
  balloon.revision = revision;
  balloon.final = final;
  return balloon;
}

SessionInfo sample_session() {
  SessionInfo info;
  info.id = "s1";
  info.started_at.unix_ms = 1767225600000;
  info.ended_at.unix_ms = 1767225660000;
  return info;
}

} // namespace

TEST(JsonlSinkTest, WritesStartBalloonAndEnd) {
  test::TempDir directory;
  const auto path = directory.file("out.jsonl");
  {
    JsonlSink sink(path.string());
    sink.on_session_start(sample_session());
    sink.on_balloon(
        sample_balloon("alice-1", "Hallo \"wereld\" — klaar", false, 3));
    sink.on_session_end(sample_session());
  }

  const std::string text = test::read_text(path);
  std::vector<json> lines;
  std::string line;
  for (char character : text) {
    if (character == '\n') {
      lines.push_back(json::parse(line));
      line.clear();
    } else {
      line.push_back(character);
    }
  }
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0]["type"], "session_start");
  EXPECT_EQ(lines[1]["type"], "balloon");
  EXPECT_EQ(lines[1]["balloon"]["text"], "Hallo \"wereld\" — klaar");
  EXPECT_EQ(lines[1]["balloon"]["revision"], 3);
  EXPECT_FALSE(lines[1]["balloon"]["final"].get<bool>());
  EXPECT_EQ(lines[2]["type"], "session_end");
}

TEST(ConversationSinkTest, SendsSnapshotOverTcp) {
  std::string error;
  Socket listener = Socket::listen_tcp("127.0.0.1", 0, error);
  ASSERT_TRUE(listener.valid()) << error;
  const std::uint16_t port = listener.local_port();
  ASSERT_NE(port, 0);

  std::mutex mutex;
  std::vector<std::string> lines;

  std::thread server([&] {
    bool timed_out = false;
    std::string accept_error;
    Socket client = listener.accept_one(2000, timed_out, accept_error);
    if (!client.valid()) {
      return;
    }
    std::string buffer;
    char data[4096];
    while (true) {
      std::string read_error;
      const int received = client.recv_some(data, sizeof(data), read_error);
      if (received <= 0) {
        break;
      }
      buffer.append(data, static_cast<std::size_t>(received));
      std::size_t position = 0;
      while ((position = buffer.find('\n')) != std::string::npos) {
        const std::lock_guard<std::mutex> lock(mutex);
        lines.push_back(buffer.substr(0, position));
        buffer.erase(0, position + 1);
      }
    }
  });

  {
    ConversationSink sink("127.0.0.1", port);
    sink.on_session_start(sample_session());
    sink.on_balloon(sample_balloon("alice-1", "Hallo", false, 1));
    sink.on_balloon(sample_balloon("alice-1", "Hallo wereld.", true, 2));
    sink.on_session_end(sample_session());
    sink.flush(3000);
  }

  listener.close();
  server.join();

  std::lock_guard<std::mutex> lock(mutex);
  ASSERT_GE(lines.size(), 4u);
  EXPECT_EQ(json::parse(lines[0])["type"], "session_start");
  EXPECT_EQ(json::parse(lines[1])["type"], "balloon");
  EXPECT_EQ(json::parse(lines[1])["balloon"]["revision"], 1);
  EXPECT_EQ(json::parse(lines[2])["balloon"]["revision"], 2);
  EXPECT_EQ(json::parse(lines.back())["type"], "session_end");
}

TEST(MultiSinkTest, FansOutToEverySink) {
  auto first = std::make_shared<test::CollectingSink>();
  auto second = std::make_shared<test::CollectingSink>();
  MultiSink multi;
  multi.add(first);
  multi.add(second);
  multi.add(nullptr);

  multi.on_session_start(sample_session());
  multi.on_balloon(sample_balloon("alice-1", "Hallo", true));
  multi.on_session_end(sample_session());

  EXPECT_EQ(first->balloons().size(), 1u);
  EXPECT_EQ(second->balloons().size(), 1u);
  EXPECT_EQ(first->starts().size(), 1u);
  EXPECT_EQ(second->ends().size(), 1u);
}

} // namespace oorin::stt
