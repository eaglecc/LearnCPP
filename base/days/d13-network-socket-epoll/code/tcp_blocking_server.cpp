// 阻塞式 TCP echo server（D13 任务 1）
//
// 模型：单线程、单连接。accept 一个连接后，循环 recv + send 原样回显，
// 直到对端关闭（recv 返回 0）或出错，close 后再 accept 下一个。
// 这正是后面 epoll 版本要对比的"一次只能服务一个客户端"的基线。

#include <arpa/inet.h>
#include <netinet/in.h>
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
constexpr std::size_t kBufSize = 4096;
constexpr int kExitOk = 0;
constexpr int kExitErr = 1;

// 解析 argv 中的端口，合法范围 1..65535；失败返回 -1。
int parse_port(const char* text) {
    errno = 0;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 65535) {
        return -1;
    }
    return static_cast<int>(value);
}

// 把 accept/getpeername 拿到的 IPv4 地址格式化成 "ip:port"。
std::string peer_to_string(const sockaddr_in& peer) {
    char ip[INET_ADDRSTRLEN] = {};
    if (inet_ntop(AF_INET, &peer.sin_addr, ip, static_cast<socklen_t>(sizeof(ip))) == nullptr) {
        return "<unknown>";
    }
    return std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));
}

// send 可能只写出一部分，循环直到 len 字节全部发出。
// MSG_NOSIGNAL：对端已关闭时返回 EPIPE 而不是触发 SIGPIPE（任务 4.2 会专门实验）。
bool send_all(int fd, const char* data, std::size_t len) {
    std::size_t off = 0;
    while (off < len) {
        const ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("send");
            return false;
        }
        off += static_cast<std::size_t>(n);
    }
    return true;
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

    const int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return kExitErr;
    }

    int yes = 1;
    if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes,
                   static_cast<socklen_t>(sizeof(yes))) < 0) {
        perror("setsockopt(SO_REUSEADDR)");
        close(listen_fd);
        return kExitErr;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(listen_fd, reinterpret_cast<const sockaddr*>(&addr),
             static_cast<socklen_t>(sizeof(addr))) < 0) {
        perror("bind");
        close(listen_fd);
        return kExitErr;
    }

    if (listen(listen_fd, SOMAXCONN) < 0) {
        perror("listen");
        close(listen_fd);
        return kExitErr;
    }

    std::cout << "blocking echo server listening on 0.0.0.0:" << port << '\n';
    std::cout.flush();

    while (true) {
        const int conn_fd = accept(listen_fd, nullptr, nullptr);
        if (conn_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            // 单次 accept 失败（如 EMFILE/ECONNABORTED）不退出服务；
            // 任务 4.4 会专门实验并细化这里的处理。
            perror("accept");
            continue;
        }

        // 任务要求用 getpeername + inet_ntop 打印客户端地址。
        sockaddr_in peer{};
        socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
        if (getpeername(conn_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len) < 0) {
            perror("getpeername");
            close(conn_fd);
            continue;
        }

        std::cout << "client connected: " << peer_to_string(peer) << '\n';
        std::cout.flush();

        char buf[kBufSize];
        while (true) {
            const ssize_t n = recv(conn_fd, buf, sizeof(buf), 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                perror("recv");
                break;
            }
            if (n == 0) {
                std::cout << "client closed: " << peer_to_string(peer) << '\n';
                break;
            }
            if (!send_all(conn_fd, buf, static_cast<std::size_t>(n))) {
                break;
            }
        }
        close(conn_fd);
    }

    return kExitOk;
}
