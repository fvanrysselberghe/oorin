#include "socket.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace oorin::stt {
namespace {

#if defined(_WIN32)
using NativeSocket = SOCKET;
using SockLen = int;
constexpr NativeSocket kInvalid = INVALID_SOCKET;

void ensure_winsock() {
  static const int initialized = [] {
    WSADATA data{};
    const int result = WSAStartup(MAKEWORD(2, 2), &data);
    return result == 0 ? 0 : result;
  }();
  if (initialized != 0) {
    throw std::runtime_error("WSAStartup failed");
  }
}

std::string last_error_text() {
  const int code = WSAGetLastError();
  char *buffer = nullptr;
  const DWORD length = FormatMessageA(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
          FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, static_cast<DWORD>(code), 0, reinterpret_cast<char *>(&buffer),
      0, nullptr);
  std::string message = "socket error " + std::to_string(code);
  if (length > 0 && buffer != nullptr) {
    message += ": ";
    message.append(buffer, length);
    while (!message.empty() &&
           (message.back() == '\n' || message.back() == '\r')) {
      message.pop_back();
    }
  }
  if (buffer != nullptr) {
    LocalFree(buffer);
  }
  return message;
}

void close_native(NativeSocket socket) {
  if (socket != kInvalid) {
    closesocket(socket);
  }
}

void shutdown_native(NativeSocket socket) {
  if (socket != kInvalid) {
    ::shutdown(socket, SD_BOTH);
  }
}

#else
using NativeSocket = int;
using SockLen = socklen_t;
constexpr NativeSocket kInvalid = -1;

void ensure_winsock() {}

std::string last_error_text() {
  return std::string("socket error: ") + std::strerror(errno);
}

void close_native(NativeSocket socket) {
  if (socket != kInvalid) {
    ::close(socket);
  }
}

void shutdown_native(NativeSocket socket) {
  if (socket != kInvalid) {
    ::shutdown(socket, SHUT_RDWR);
  }
}
#endif

void set_nodelay_native(NativeSocket socket) {
  int enabled = 1;
  setsockopt(socket, IPPROTO_TCP, TCP_NODELAY,
             reinterpret_cast<const char *>(&enabled), sizeof(enabled));
}

std::intptr_t to_handle(NativeSocket socket) {
  return static_cast<std::intptr_t>(socket);
}

NativeSocket from_handle(std::intptr_t handle) {
  return static_cast<NativeSocket>(handle);
}

} // namespace

Socket::~Socket() { close(); }

Socket::Socket(Socket &&other) noexcept : handle_(other.handle_) {
  other.handle_ = to_handle(kInvalid);
}

Socket &Socket::operator=(Socket &&other) noexcept {
  if (this != &other) {
    close();
    handle_ = other.handle_;
    other.handle_ = to_handle(kInvalid);
  }
  return *this;
}

bool Socket::valid() const noexcept { return handle_ != to_handle(kInvalid); }

Socket Socket::connect_tcp(const std::string &host, std::uint16_t port,
                           std::string &error) {
  try {
    ensure_winsock();
  } catch (const std::exception &exception) {
    error = exception.what();
    return Socket();
  }

  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;

  addrinfo *results = nullptr;
  const std::string service = std::to_string(port);
  const int lookup =
      getaddrinfo(host.c_str(), service.c_str(), &hints, &results);
  if (lookup != 0) {
#if defined(_WIN32)
    error = "cannot resolve " + host + ": " + std::to_string(lookup);
#else
    error = "cannot resolve " + host + ": " + gai_strerror(lookup);
#endif
    return Socket();
  }

  NativeSocket connected = kInvalid;
  for (addrinfo *entry = results; entry != nullptr; entry = entry->ai_next) {
    NativeSocket candidate =
        ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
    if (candidate == kInvalid) {
      continue;
    }
    if (::connect(candidate, entry->ai_addr,
                  static_cast<int>(entry->ai_addrlen)) == 0) {
      connected = candidate;
      break;
    }
    close_native(candidate);
  }
  freeaddrinfo(results);

  if (connected == kInvalid) {
    error = "cannot connect to " + host + ":" + service + " (" +
            last_error_text() + ")";
    return Socket();
  }
  set_nodelay_native(connected);
  return Socket(to_handle(connected));
}

Socket Socket::listen_tcp(const std::string &host, std::uint16_t port,
                          std::string &error) {
  try {
    ensure_winsock();
  } catch (const std::exception &exception) {
    error = exception.what();
    return Socket();
  }

  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;
  hints.ai_flags = AI_PASSIVE;

  addrinfo *results = nullptr;
  const std::string service = std::to_string(port);
  const char *node = host.empty() ? nullptr : host.c_str();
  const int lookup = getaddrinfo(node, service.c_str(), &hints, &results);
  if (lookup != 0) {
    error = "cannot resolve listen address";
    return Socket();
  }

  NativeSocket listener = kInvalid;
  for (addrinfo *entry = results; entry != nullptr; entry = entry->ai_next) {
    NativeSocket candidate =
        ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
    if (candidate == kInvalid) {
      continue;
    }
    int reuse = 1;
    setsockopt(candidate, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char *>(&reuse), sizeof(reuse));
    if (::bind(candidate, entry->ai_addr,
               static_cast<int>(entry->ai_addrlen)) == 0 &&
        ::listen(candidate, 8) == 0) {
      listener = candidate;
      break;
    }
    close_native(candidate);
  }
  freeaddrinfo(results);

  if (listener == kInvalid) {
    error = "cannot listen on " + host + ":" + service + " (" +
            last_error_text() + ")";
    return Socket();
  }
  return Socket(to_handle(listener));
}

std::uint16_t Socket::local_port() const {
  if (!valid()) {
    return 0;
  }
  sockaddr_storage address{};
  SockLen length = static_cast<SockLen>(sizeof(address));
  if (getsockname(from_handle(handle_), reinterpret_cast<sockaddr *>(&address),
                  &length) != 0) {
    return 0;
  }
  if (address.ss_family == AF_INET) {
    return ntohs(reinterpret_cast<sockaddr_in *>(&address)->sin_port);
  }
  if (address.ss_family == AF_INET6) {
    return ntohs(reinterpret_cast<sockaddr_in6 *>(&address)->sin6_port);
  }
  return 0;
}

Socket Socket::accept_one(int timeout_ms, bool &timed_out, std::string &error) {
  timed_out = false;
  error.clear();
  if (!valid()) {
    error = "invalid listening socket";
    return Socket();
  }

  fd_set readable;
  FD_ZERO(&readable);
  FD_SET(from_handle(handle_), &readable);
  timeval timeout{};
  timeout.tv_sec = timeout_ms / 1000;
  timeout.tv_usec = (timeout_ms % 1000) * 1000;

#if defined(_WIN32)
  const int ready = select(0, &readable, nullptr, nullptr, &timeout);
#else
  const int ready =
      select(from_handle(handle_) + 1, &readable, nullptr, nullptr, &timeout);
#endif
  if (ready == 0) {
    timed_out = true;
    return Socket();
  }
  if (ready < 0) {
    error = last_error_text();
    return Socket();
  }

  sockaddr_storage address{};
  SockLen length = static_cast<SockLen>(sizeof(address));
  NativeSocket accepted = ::accept(
      from_handle(handle_), reinterpret_cast<sockaddr *>(&address), &length);
  if (accepted == kInvalid) {
    error = last_error_text();
    return Socket();
  }
  set_nodelay_native(accepted);
  return Socket(to_handle(accepted));
}

int Socket::recv_some(void *data, std::size_t size, std::string &error) {
  if (!valid()) {
    error = "invalid socket";
    return -1;
  }
  const int received = ::recv(from_handle(handle_), static_cast<char *>(data),
                              static_cast<int>(size), 0);
  if (received == 0) {
    return 0;
  }
  if (received < 0) {
    error = last_error_text();
    return -1;
  }
  return received;
}

bool Socket::send_all(const void *data, std::size_t size, std::string &error) {
  if (!valid()) {
    error = "invalid socket";
    return false;
  }
  const auto *bytes = static_cast<const char *>(data);
  std::size_t offset = 0;
  while (offset < size) {
    int sent = 0;
#if defined(_WIN32)
    sent = ::send(from_handle(handle_), bytes + offset,
                  static_cast<int>(size - offset), 0);
#else
    sent = static_cast<int>(::send(from_handle(handle_), bytes + offset,
                                   size - offset,
#ifdef MSG_NOSIGNAL
                                   MSG_NOSIGNAL
#else
                                   0
#endif
                                   ));
#endif
    if (sent <= 0) {
      error = last_error_text();
      return false;
    }
    offset += static_cast<std::size_t>(sent);
  }
  return true;
}

void Socket::set_nodelay() {
  if (valid()) {
    set_nodelay_native(from_handle(handle_));
  }
}

void Socket::shutdown_both() noexcept {
  if (valid()) {
    shutdown_native(from_handle(handle_));
  }
}

void Socket::close() noexcept {
  if (valid()) {
    close_native(from_handle(handle_));
    handle_ = to_handle(kInvalid);
  }
}

} // namespace oorin::stt
