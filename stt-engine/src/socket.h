#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace oorin::stt {

// Minimal blocking TCP socket wrapper. Windows SOCKET and POSIX fd are hidden
// behind one handle. All methods are not thread-safe; a socket is owned by one
// thread at a time (the ingest server closes a client from the accept thread
// as a stop signal, which is the one exception and is handled by the OS).
class Socket {
public:
    Socket() = default;
    ~Socket();

    Socket(const Socket &) = delete;
    Socket & operator=(const Socket &) = delete;
    Socket(Socket && other) noexcept;
    Socket & operator=(Socket && other) noexcept;

    static Socket connect_tcp(const std::string & host, std::uint16_t port,
                              std::string & error);
    static Socket listen_tcp(const std::string & host, std::uint16_t port,
                             std::string & error);

    bool valid() const noexcept;
    std::uint16_t local_port() const;

    // Blocks up to timeout_ms. Returns an invalid socket on timeout or error;
    // `timed_out` distinguishes the two.
    Socket accept_one(int timeout_ms, bool & timed_out, std::string & error);

    // Returns >0 bytes read, 0 when the peer closed, -1 on error.
    int recv_some(void * data, std::size_t size, std::string & error);

    bool send_all(const void * data, std::size_t size, std::string & error);

    void set_nodelay();
    void shutdown_both() noexcept;
    void close() noexcept;

    std::intptr_t handle() const noexcept { return handle_; }

private:
    explicit Socket(std::intptr_t handle) : handle_(handle) {}
    std::intptr_t handle_ = -1;
};

} // namespace oorin::stt
