// epoll LT / ET 对照实验（D13 任务 3.4）
//
// 用法：./epoll_lt_et <lt|et|etfix> [port]
//
// 客户端一次发送 1 MiB，服务端每个可读事件只 recv 1024 字节：
//   lt    : 水平触发（默认）。没处理完的数据会继续触发事件，能慢慢读完。
//   et    : 边缘触发。每次事件只读 1024 字节就返回，剩余数据不再触发事件，
//           连接看起来“卡死”。
//   etfix : 边缘触发 + 循环 recv 到 EAGAIN，恢复正常。

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

enum class Mode { LT, ET, ET_FIXED };

constexpr int kDefaultPort = 9000;
constexpr int kMaxEvents = 64;
constexpr std::size_t kReadChunk = 1024;
constexpr std::size_t kTotalExpected = 1024 * 1024;   // 1 MiB
constexpr int kExitOk = 0;
constexpr int kExitErr = 1;

const char* mode_name(Mode mode) {
    switch (mode) {
        case Mode::LT:
            return "lt";
        case Mode::ET:
            return "et";
        case Mode::ET_FIXED:
            return "etfix";
    }
    return "?";
}

bool parse_mode(const char* text, Mode& mode) {
    if (std::strcmp(text, "lt") == 0) {
        mode = Mode::LT;
        return true;
    }
    if (std::strcmp(text, "et") == 0) {
        mode = Mode::ET;
        return true;
    }
    if (std::strcmp(text, "etfix") == 0) {
        mode = Mode::ET_FIXED;
        return true;
    }
    return false;
}

int parse_port(const char* text) {
    errno = 0;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 65535) {
        return -1;
    }
    return static_cast<int>(value);
}

std::string peer_to_string(const sockaddr_in& peer) {
    char ip[INET_ADDRSTRLEN] = {};
    if (inet_ntop(AF_INET, &peer.sin_addr, ip, static_cast<socklen_t>(sizeof(ip))) == nullptr) {
        return "<unknown>";
    }
    return std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));
}

bool set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        perror("fcntl(F_GETFL)");
        return false;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("fcntl(F_SETFL, O_NONBLOCK)");
        return false;
    }
    return true;
}

int make_listen_fd(int port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes,
                   static_cast<socklen_t>(sizeof(yes))) < 0) {
        perror("setsockopt(SO_REUSEADDR)");
        close(fd);
        return -1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr),
             static_cast<socklen_t>(sizeof(addr))) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, SOMAXCONN) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }
    if (!set_nonblocking(fd)) {
        close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 2 || argc > 3) {
        std::cerr << "usage: " << argv[0] << " <lt|et|etfix> [port]\n";
        return kExitErr;
    }

    Mode mode = Mode::LT;
    if (!parse_mode(argv[1], mode)) {
        std::cerr << "invalid mode: " << argv[1] << " (expect lt|et|etfix)\n";
        return kExitErr;
    }

    int port = kDefaultPort;
    if (argc == 3) {
        port = parse_port(argv[2]);
        if (port < 0) {
            std::cerr << "invalid port: " << argv[2] << " (expect 1-65535)\n";
            return kExitErr;
        }
    }

    const int listen_fd = make_listen_fd(port);
    if (listen_fd < 0) {
        return kExitErr;
    }

    const int epfd = epoll_create1(EPOLL_CLOEXEC);
    if (epfd < 0) {
        perror("epoll_create1");
        close(listen_fd);
        return kExitErr;
    }

    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = listen_fd;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev) < 0) {
        perror("epoll_ctl(ADD listen_fd)");
        close(epfd);
        close(listen_fd);
        return kExitErr;
    }

    std::cout << "epoll_lt_et mode=" << mode_name(mode)
              << " listening on 0.0.0.0:" << port << '\n';
    std::cout.flush();
    // 实验程序会被 timeout/信号杀掉，日志要立即刷出，避免块缓冲丢失输出。
    std::cout << std::unitbuf;

    std::size_t total = 0;
    int events_seen = 0;
    bool done_reported = false;

    epoll_event events[kMaxEvents];
    char buf[4096];

    while (true) {
        const int n = epoll_wait(epfd, events, kMaxEvents, -1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("epoll_wait");
            break;
        }

        for (int i = 0; i < n; ++i) {
            const int fd = events[i].data.fd;
            const std::uint32_t mask = events[i].events;

            if (fd == listen_fd) {
                // ET 下 accept 也必须循环到 EAGAIN，否则会漏掉同一批新连接。
                while (true) {
                    sockaddr_in peer{};
                    socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
                    const int conn_fd = accept4(listen_fd, reinterpret_cast<sockaddr*>(&peer),
                                                &peer_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (conn_fd < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break;
                        }
                        if (errno == EINTR) {
                            continue;
                        }
                        perror("accept4");
                        break;
                    }

                    std::cout << "accepted conn_fd=" << conn_fd
                              << " from " << peer_to_string(peer) << '\n';
                    std::cout.flush();

                    total = 0;
                    events_seen = 0;
                    done_reported = false;

                    epoll_event cev{};
                    cev.events = EPOLLIN | EPOLLRDHUP;
                    if (mode != Mode::LT) {
                        cev.events |= EPOLLET;
                    }
                    cev.data.fd = conn_fd;
                    if (epoll_ctl(epfd, EPOLL_CTL_ADD, conn_fd, &cev) < 0) {
                        perror("epoll_ctl(ADD conn_fd)");
                        close(conn_fd);
                    }
                }
                continue;
            }

            if ((mask & (EPOLLERR | EPOLLHUP)) != 0) {
                std::cout << "conn_fd=" << fd << " EPOLLERR/EPOLLHUP events=0x"
                          << std::hex << mask << std::dec << ", close\n";
                epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                close(fd);
                continue;
            }

            if ((mask & (EPOLLIN | EPOLLRDHUP)) == 0) {
                continue;
            }

            ++events_seen;
            bool closed = false;

            if (mode == Mode::ET_FIXED) {
                // ET 的正确写法：把当前所有可用数据一次读到 EAGAIN。
                while (true) {
                    const ssize_t nread = recv(fd, buf, sizeof(buf), 0);
                    if (nread > 0) {
                        total += static_cast<std::size_t>(nread);
                        continue;
                    }
                    if (nread == 0) {
                        closed = true;
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    perror("recv");
                    closed = true;
                    break;
                }
                std::cout << "etfix event=" << events_seen << " total=" << total << '\n';
            } else {
                // lt 与 et 的“错误示范”：每个事件只读 1024 字节。
                const ssize_t nread = recv(fd, buf, kReadChunk, 0);
                if (nread > 0) {
                    total += static_cast<std::size_t>(nread);
                    if (events_seen <= 3 || events_seen % 64 == 0 ||
                        total >= kTotalExpected) {
                        std::cout << mode_name(mode) << " event=" << events_seen
                                  << " recv=" << nread << " total=" << total << '\n';
                    }
                } else if (nread == 0) {
                    closed = true;
                } else if (errno == EINTR) {
                    // 这次事件没读成；LT 会再次通知，ET 交给后续状态变化。
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    // 本轮没有更多数据，等下一次事件。
                } else {
                    perror("recv");
                    closed = true;
                }
            }

            if (total >= kTotalExpected && !done_reported) {
                done_reported = true;
                std::cout << "done: total=" << total
                          << " bytes, events=" << events_seen << '\n';
            }

            if (closed) {
                std::cout << "conn_fd=" << fd << " closed, total=" << total << '\n';
                epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                close(fd);
            }
        }
    }

    close(epfd);
    close(listen_fd);
    return kExitOk;
}
