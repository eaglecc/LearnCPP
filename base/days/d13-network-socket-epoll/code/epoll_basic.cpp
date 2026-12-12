// epoll 最小骨架（D13 任务 3.3）
//
// 只做：监听 + accept + 打印地址 + 注册新 fd。
// 不做数据收发：连接 fd 第一次可读时打印事件并关闭，避免 LT 模式下忙等。
//
// 用法：./epoll_basic [port]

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
#include <iostream>
#include <string>

namespace {

constexpr int kDefaultPort = 9000;
constexpr int kMaxEvents = 64;
constexpr int kExitOk = 0;
constexpr int kExitErr = 1;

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
    if (argc > 2) {
        std::cerr << "usage: " << argv[0] << " [port]\n";
        return kExitErr;
    }

    int port = kDefaultPort;
    if (argc == 2) {
        port = parse_port(argv[1]);
        if (port < 0) {
            std::cerr << "invalid port: " << argv[1] << " (expect 1-65535)\n";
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

    std::cout << "epoll_basic listening on 0.0.0.0:" << port
              << ", listen_fd=" << listen_fd << ", epfd=" << epfd << '\n';
    std::cout.flush();

    epoll_event events[kMaxEvents];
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
                // LT 模式下 listen_fd 会一直可读，必须循环 accept 到 EAGAIN。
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

                    epoll_event cev{};
                    cev.events = EPOLLIN | EPOLLRDHUP;
                    cev.data.fd = conn_fd;
                    if (epoll_ctl(epfd, EPOLL_CTL_ADD, conn_fd, &cev) < 0) {
                        perror("epoll_ctl(ADD conn_fd)");
                        close(conn_fd);
                    }
                }
                continue;
            }

            std::cout << "event on conn_fd=" << fd << " events=0x" << std::hex << mask << std::dec;
            if ((mask & EPOLLIN) != 0) {
                std::cout << " EPOLLIN";
            }
            if ((mask & EPOLLRDHUP) != 0) {
                std::cout << " EPOLLRDHUP";
            }
            if ((mask & EPOLLHUP) != 0) {
                std::cout << " EPOLLHUP";
            }
            if ((mask & EPOLLERR) != 0) {
                std::cout << " EPOLLERR";
            }
            std::cout << " (basic demo: close without reading)\n";
            std::cout.flush();

            epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
            close(fd);
        }
    }

    close(epfd);
    close(listen_fd);
    return kExitOk;
}
