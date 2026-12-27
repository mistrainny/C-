// internet.h - Windows Winsock 简化封装（带别名）
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#include <windows.h>

#include <string>
#include <string_view>
#include <optional>
#include <vector>
#include <stdexcept>
#include <cstring>
#include <cstdint>
#include <cerrno>

#pragma comment(lib, "ws2_32.lib")

namespace net {

    // ============ 人话别名 ============
    inline constexpr int IPv4 = AF_INET;
    inline constexpr int IPv6 = AF_INET6;
    inline constexpr int AnyFamily = AF_UNSPEC;

    inline constexpr int TCP = SOCK_STREAM;
    inline constexpr int UDP = SOCK_DGRAM;
    inline constexpr int TCPProto = IPPROTO_TCP;
    inline constexpr int UDPProto = IPPROTO_UDP;

    inline constexpr short Readable = POLLRDNORM;
    inline constexpr short Writable = POLLWRNORM;
    inline constexpr short ErrorEvt = POLLERR;

    // ============ Winsock 初始化（RAII，全局一次） ============
    class WinsockInit {
    public:
        WinsockInit() {
            WSADATA wsa{};
            int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
            if (rc != 0) throw std::runtime_error("WSAStartup failed: " + std::to_string(rc));
        }
        ~WinsockInit() { WSACleanup(); }
        WinsockInit(const WinsockInit&) = delete;
        WinsockInit& operator=(const WinsockInit&) = delete;
    };

    inline WinsockInit g_winsock_init;

    // ============ 错误处理 ============
    class NetError : public std::runtime_error {
    public:
        explicit NetError(const std::string& msg, int err = WSAGetLastError())
            : std::runtime_error(msg + ": WSAError " + std::to_string(err)), code_(err) {}
        int code() const { return code_; }
    private:
        int code_;
    };

    inline void check(bool ok, const char* what) {
        if (!ok) throw NetError(what);
    }

    // ============ 地址抽象（IPv4 + IPv6） ============
    struct Address {
        sockaddr_storage ss{};
        int len = 0;

        bool is_v4() const { return ss.ss_family == AF_INET; }
        bool is_v6() const { return ss.ss_family == AF_INET6; }

        std::string ip() const {
            char buf[INET6_ADDRSTRLEN]{};
            if (is_v4()) {
                auto* sin = reinterpret_cast<const sockaddr_in*>(&ss);
                inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf));
            }
            else if (is_v6()) {
                auto* sin6 = reinterpret_cast<const sockaddr_in6*>(&ss);
                inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf));
            }
            else {
                return "unknown";
            }
            return buf;
        }

        uint16_t port() const {
            if (is_v4()) return ntohs(reinterpret_cast<const sockaddr_in*>(&ss)->sin_port);
            if (is_v6()) return ntohs(reinterpret_cast<const sockaddr_in6*>(&ss)->sin6_port);
            return 0;
        }

        std::string to_string() const {
            return ip() + ":" + std::to_string(port());
        }
    };

    // ============ Socket 封装 ============
    class Socket {
    public:
        Socket() : fd_(INVALID_SOCKET) {}
        explicit Socket(SOCKET fd) : fd_(fd) {}
        Socket(int domain, int type, int protocol = 0) {
            fd_ = ::socket(domain, type, protocol);
            check(fd_ != INVALID_SOCKET, "socket");
        }

        Socket(const Socket&) = delete;
        Socket& operator=(const Socket&) = delete;

        Socket(Socket&& other) noexcept : fd_(other.fd_) { other.fd_ = INVALID_SOCKET; }
        Socket& operator=(Socket&& other) noexcept {
            if (this != &other) { close(); fd_ = other.fd_; other.fd_ = INVALID_SOCKET; }
            return *this;
        }

        ~Socket() { close(); }

        SOCKET fd() const { return fd_; }
        bool valid() const { return fd_ != INVALID_SOCKET; }

        void close() {
            if (fd_ != INVALID_SOCKET) { ::closesocket(fd_); fd_ = INVALID_SOCKET; }
        }

        // ---- 绑定 ----
        Socket& bind(const std::string& host, uint16_t port, int family = IPv4,
            int flags = AI_PASSIVE) {
            addrinfo hints{}, * res = nullptr;
            hints.ai_family = family;
            hints.ai_socktype = TCP;
            hints.ai_flags = flags;
            std::string port_str = std::to_string(port);
            int rc = getaddrinfo(host.empty() ? nullptr : host.c_str(),
                port_str.c_str(), &hints, &res);
            if (rc != 0) throw NetError("getaddrinfo: " + std::string(gai_strerrorA(rc)));

            bool bound = false;
            for (auto* p = res; p; p = p->ai_next) {
                if (::bind(fd_, p->ai_addr, static_cast<int>(p->ai_addrlen)) == 0) {
                    bound = true;
                    break;
                }
            }
            freeaddrinfo(res);
            check(bound, "bind");
            return *this;
        }

        Socket& bind_any(uint16_t port) { return bind("0.0.0.0", port, IPv4); }
        Socket& bind_loopback(uint16_t port) { return bind("127.0.0.1", port, IPv4); }
        Socket& bind_v4(uint16_t port) { return bind("0.0.0.0", port, IPv4); }

        // ---- 监听 ----
        Socket& listen(int backlog = SOMAXCONN) {
            check(::listen(fd_, backlog) == 0, "listen");
            return *this;
        }

        // ---- 连接（阻塞） ----
        Socket& connect(const std::string& host, uint16_t port) {
            addrinfo hints{}, * res = nullptr;
            hints.ai_family = AnyFamily;
            hints.ai_socktype = TCP;
            std::string port_str = std::to_string(port);
            int rc = getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
            if (rc != 0) throw NetError("getaddrinfo: " + std::string(gai_strerrorA(rc)));

            bool connected = false;
            int last_err = 0;
            for (auto* p = res; p; p = p->ai_next) {
                int r = ::connect(fd_, p->ai_addr, static_cast<int>(p->ai_addrlen));
                if (r == 0) { connected = true; break; }
                last_err = WSAGetLastError();
            }
            freeaddrinfo(res);
            if (!connected) throw NetError("connect", last_err);
            return *this;
        }

        // ---- 非阻塞 connect ----
        bool connect_nonblocking(const std::string& host, uint16_t port) {
            addrinfo hints{}, * res = nullptr;
            hints.ai_family = AnyFamily;
            hints.ai_socktype = TCP;
            std::string port_str = std::to_string(port);
            int rc = getaddrinfo(host.c_str(), port_str.c_str(), &hints, &res);
            if (rc != 0) throw NetError("getaddrinfo: " + std::string(gai_strerrorA(rc)));

            u_long nb = 1;
            check(ioctlsocket(fd_, FIONBIO, &nb) == 0, "ioctlsocket nonblocking");

            int r = ::connect(fd_, res->ai_addr, static_cast<int>(res->ai_addrlen));
            freeaddrinfo(res);

            if (r == 0) return true;
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS) return false;
            throw NetError("connect_nonblocking", err);
        }

        bool wait_connect(int timeout_ms = -1) {
            WSAPOLLFD p{ fd_, Writable, 0 };
            int n = ::WSAPoll(&p, 1, timeout_ms);
            if (n <= 0) throw NetError("wait_connect poll timeout/error");

            int err = 0;
            int len = sizeof(err);
            check(getsockopt(fd_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) == 0,
                "getsockopt SO_ERROR");
            if (err != 0) throw NetError("wait_connect failed", err);
            return true;
        }

        // ---- 接受连接 ----
        std::optional<Socket> accept() {
            SOCKET client = ::accept(fd_, nullptr, nullptr);
            if (client == INVALID_SOCKET) return std::nullopt;
            return Socket(client);
        }

        std::optional<Socket> accept(Address& peer) {
            peer.len = sizeof(peer.ss);
            SOCKET client = ::accept(fd_, reinterpret_cast<sockaddr*>(&peer.ss), &peer.len);
            if (client == INVALID_SOCKET) return std::nullopt;
            return Socket(client);
        }

        // ---- 发送/接收 ----
        int send(std::string_view data) {
            int n = ::send(fd_, data.data(), static_cast<int>(data.size()), 0);
            check(n != SOCKET_ERROR, "send");
            return n;
        }

        int send_all(std::string_view data) {
            size_t sent = 0;
            while (sent < data.size()) {
                int n = ::send(fd_, data.data() + sent,
                    static_cast<int>(data.size() - sent), 0);
                check(n != SOCKET_ERROR && n > 0, "send_all");
                sent += static_cast<size_t>(n);
            }
            return static_cast<int>(sent);
        }

        std::optional<std::string> recv(size_t max_len = 4096) {
            std::string buf(max_len, '\0');
            int n = ::recv(fd_, buf.data(), static_cast<int>(max_len), 0);
            if (n <= 0) return std::nullopt;
            buf.resize(static_cast<size_t>(n));
            return buf;
        }

        std::string recv_all() {
            std::string result;
            char buf[4096];
            while (true) {
                int n = ::recv(fd_, buf, sizeof(buf), 0);
                if (n <= 0) break;
                result.append(buf, static_cast<size_t>(n));
            }
            return result;
        }

        // ---- 选项 ----
        Socket& reuse_addr(bool on = true) {
            int v = on;
            ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR,
                reinterpret_cast<const char*>(&v), sizeof(v));
            return *this;
        }

        Socket& no_delay(bool on = true) {
            int v = on;
            ::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY,
                reinterpret_cast<const char*>(&v), sizeof(v));
            return *this;
        }

        Socket& nonblocking(bool on = true) {
            u_long v = on ? 1 : 0;
            check(ioctlsocket(fd_, FIONBIO, &v) == 0, "ioctlsocket");
            return *this;
        }

        Socket& timeout(int seconds) {
            DWORD ms = static_cast<DWORD>(seconds) * 1000;
            ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO,
                reinterpret_cast<const char*>(&ms), sizeof(ms));
            ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO,
                reinterpret_cast<const char*>(&ms), sizeof(ms));
            return *this;
        }

        Socket& keepalive(bool on = true, int idle = 60, int interval = 30) {
            int v = on;
            ::setsockopt(fd_, SOL_SOCKET, SO_KEEPALIVE,
                reinterpret_cast<const char*>(&v), sizeof(v));
            if (on) {
                ::setsockopt(fd_, IPPROTO_TCP, TCP_KEEPIDLE,
                    reinterpret_cast<const char*>(&idle), sizeof(idle));
                ::setsockopt(fd_, IPPROTO_TCP, TCP_KEEPINTVL,
                    reinterpret_cast<const char*>(&interval), sizeof(interval));
            }
            return *this;
        }

        // ---- WSAPoll 等待 ----
        short wait(short events, int timeout_ms = -1) {
            WSAPOLLFD p{ fd_, events, 0 };
            int n = ::WSAPoll(&p, 1, timeout_ms);
            if (n < 0) throw NetError("WSAPoll");
            return p.revents;
        }

    private:
        SOCKET fd_;
    };

    // ============ 工厂（默认 IPv4） ============
    inline Socket tcp_server(int family = IPv4) { return Socket(family, TCP, TCPProto); }
    inline Socket tcp_client(int family = IPv4) { return Socket(family, TCP, TCPProto); }
    inline Socket udp_socket(int family = IPv4) { return Socket(family, UDP, UDPProto); }

    // ============ DNS 解析 ============
    inline std::vector<Address> resolve(const std::string& host, uint16_t port = 0) {
        addrinfo hints{}, * res = nullptr;
        hints.ai_family = AnyFamily;
        hints.ai_socktype = TCP;
        std::string port_str = port ? std::to_string(port) : "";
        int rc = getaddrinfo(host.c_str(), port ? port_str.c_str() : nullptr, &hints, &res);
        if (rc != 0) throw NetError("getaddrinfo: " + std::string(gai_strerrorA(rc)));

        std::vector<Address> addrs;
        for (auto* p = res; p; p = p->ai_next) {
            Address a;
            std::memcpy(&a.ss, p->ai_addr, p->ai_addrlen);
            a.len = static_cast<int>(p->ai_addrlen);
            addrs.push_back(a);
        }
        freeaddrinfo(res);
        return addrs;
    }

    // ============ 多路复用等待器 ============
    class Poller {
    public:
        void add(SOCKET fd, short events) {
            pollfds_.push_back(WSAPOLLFD{ fd, events, 0 });
        }

        void clear() { pollfds_.clear(); }

        struct Event {
            SOCKET fd;
            short revents;
        };

        std::vector<Event> wait(int timeout_ms = -1) {
            int n = ::WSAPoll(pollfds_.data(), static_cast<ULONG>(pollfds_.size()), timeout_ms);
            if (n < 0) throw NetError("WSAPoll");
            std::vector<Event> result;
            if (n == 0) return result;
            for (auto& p : pollfds_) {
                if (p.revents != 0) result.push_back({ p.fd, p.revents });
            }
            return result;
        }

        std::vector<WSAPOLLFD>& raw() { return pollfds_; }

    private:
        std::vector<WSAPOLLFD> pollfds_;
    };

} // namespace net