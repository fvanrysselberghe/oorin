#include "../asr.h"
#include "../config.h"
#include "../engine.h"
#include "../ingest_server.h"
#include "../log.h"
#include "../scripted_asr.h"
#include "../sink.h"

#if defined(OORIN_HAVE_AUDIO_CPP)
#include "audio/asr_audio_cpp.h"
#endif

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop{false};

void handle_signal(int) { g_stop.store(true); }

std::shared_ptr<oorin::stt::ITranscriber>
make_transcriber(const oorin::stt::Config &config) {
  std::string mode = config.asr;
  if (mode == "auto") {
    mode = config.model_path.empty() ? "scripted" : "audio_cpp";
  }

  if (mode == "scripted") {
    auto transcriber = std::make_shared<oorin::stt::ScriptedTranscriber>();
    transcriber->set_language(config.language);
    oorin::stt::Logger::instance().warn(
        "using the scripted ASR backend; live audio will not produce text");
    return transcriber;
  }

  if (mode == "audio_cpp") {
#if defined(OORIN_HAVE_AUDIO_CPP)
    oorin::stt::AudioCppConfig asr_config;
    asr_config.model_path = config.model_path;
    asr_config.model_spec_override = config.model_spec_override;
    asr_config.language = config.language;
    asr_config.backend = config.backend;
    asr_config.device = config.device;
    asr_config.threads = config.threads;
    asr_config.chunk_seconds = config.chunk_seconds;
    asr_config.partial_seconds = config.partial_seconds;
    return oorin::stt::make_audio_cpp_transcriber(asr_config);
#else
    throw std::runtime_error(
        "this build has no audio.cpp backend; rebuild with "
        "-DOOORIN_WITH_AUDIO_CPP=ON and -DOOORIN_AUDIO_CPP_DIR=<checkout>");
#endif
  }

  throw std::runtime_error("unsupported ASR mode: " + mode);
}

} // namespace

int main(int argc, char **argv) {
  using namespace oorin::stt;

  try {
    Config config = parse_config(argc, argv);
    Logger::instance().set_level(config.log_level);

    if (config.help) {
      std::cout << usage_text();
      return 0;
    }
    if (config.version) {
      std::cout << "oorin-stt-engine 0.1.0\n";
      return 0;
    }

    auto transcriber = make_transcriber(config);

    auto multi = std::make_shared<MultiSink>();
    if (!config.jsonl_path.empty()) {
      multi->add(std::make_shared<JsonlSink>(config.jsonl_path));
    }
    std::shared_ptr<ConversationSink> conversation;
    if (config.conversation_enabled && config.conversation_port != 0) {
      conversation = std::make_shared<ConversationSink>(
          config.conversation_host, config.conversation_port);
      multi->add(conversation);
    }

    EngineConfig engine_config;
    engine_config.session_id = config.session_id;
    engine_config.language = config.language;
    engine_config.balloon.language = config.language;
    engine_config.balloon.max_sentences = config.max_sentences;
    engine_config.balloon.silence_gap_ms = config.silence_gap_ms;
    engine_config.inline_execution = config.inline_execution;
    engine_config.order_hold_ms = config.order_hold_ms;

    Engine engine(engine_config, transcriber, multi);
    engine.start();

    IngestServer server(engine, config.listen_host, config.listen_port);
    server.start();

    std::cout << "oorin-stt-engine listening on " << config.listen_host << ":"
              << server.port() << " (session " << config.session_id << ")\n";
    if (conversation) {
      std::cout << "conversation ingest: " << config.conversation_host << ":"
                << config.conversation_port << "\n";
    }
    if (!config.jsonl_path.empty()) {
      std::cout << "jsonl output: " << config.jsonl_path << "\n";
    }

    std::signal(SIGINT, handle_signal);
#if defined(SIGTERM)
    std::signal(SIGTERM, handle_signal);
#endif

    while (!g_stop.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "shutting down\n";
    server.stop();
    engine.stop();
    if (conversation) {
      conversation->flush(2000);
    }
    return 0;
  } catch (const std::exception &exception) {
    std::cerr << "oorin-stt-engine: " << exception.what() << "\n";
    return 2;
  }
}
