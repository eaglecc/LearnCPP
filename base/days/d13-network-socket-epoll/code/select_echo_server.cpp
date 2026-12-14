// select 单线程 TCP echo server（D13 任务 3.2 配套实验）
//
// 演示 select 的完整用法：
//   1. 把 listen_fd 和所有客户端 fd 放进 fd_set；
//   2. 每轮 select 前重建 fd_set（select 会改写它，不能复用）；
//   3. nfds 取 max_fd + 1；
//   4. accept / recv 都按非阻塞方式循环到 EAGAIN；
//   5. fd 必须 < FD_SETSIZE（通常是 1024），否则 FD_SET 是未定义行为。
//
// 用法：./select_echo_server [port]
// 测试：printf 'hello\n' | nc -N 127.0.0.1 9000
//       （-N 表示 stdin EOF 后关闭 socket；不加 -N 时 nc 会继续等，需 Ctrl+C）

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int kDefaultPort = 9000;
constexpr int kMaxClients = 64;
constexpr int kExitOk = 0;
constexpr int kExitErr = 1;

struct Client {
    int fd = -1;
    std::string out;   // 还没发完的回显数据
};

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
    if (inet_ntop(AF_INET, &peer.sin_addr, ip,
                  static_cast<socklen_t>(sizeof(ip))) == nullptr) {
        return "<unknown>";
    }
    return std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));
}

// SOCK_NONBLOCK | SOCK_CLOEXEC 一步到位，listen fd 和连接 fd 都不需要 fcntl。
int make_listen_fd(int port) {
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        std::perror("socket");
        return -1;
    }

    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes,
                   static_cast<socklen_t>(sizeof(yes))) < 0) {
        std::perror("setsockopt(SO_REUSEADDR)");
        close(fd);
        return -1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr),
             static_cast<socklen_t>(sizeof(addr))) < 0) {
        std::perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, SOMAXCONN) < 0) {
        std::perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

// 返回 false 表示连接已不可用，需要关闭。
bool flush_client(Client& client) {
    while (!client.out.empty()) {
        const ssize_t n = send(client.fd, client.out.data(), client.out.size(),
                               MSG_NOSIGNAL);
        if (n > 0) {
            client.out.erase(0, static_cast<std::size_t>(n));
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;   // 发送缓冲区满，剩余数据等下次可写事件
        } else {
            std::perror("send");
            return false;
        }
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

    const int listen_fd = make_listen_fd(port);
    if (listen_fd < 0) {
        return kExitErr;
    }
    if (listen_fd >= FD_SETSIZE) {
        std::cerr << "listen_fd " << listen_fd << " >= FD_SETSIZE "
                  << FD_SETSIZE << ", select cannot handle it\n";
        close(listen_fd);
        return kExitErr;
    }
    std::cout << "[listen] port=" << port << ", fd=" << listen_fd
              << ", FD_SETSIZE=" << FD_SETSIZE << '\n';

    std::vector<Client> clients;

    for (;;) {
        // 每轮必须重建：select 返回时会把 fd_set 改写成“就绪集合”，
        // 直接复用上一轮的结果会漏掉 fd。
        fd_set read_set;
        fd_set write_set;
        FD_ZERO(&read_set);
        FD_ZERO(&write_set);

        FD_SET(listen_fd, &read_set);
        int max_fd = listen_fd;

        for (const Client& client : clients) {
            FD_SET(client.fd, &read_set); // 读：收数据/发现对端关闭
            if (!client.out.empty()) {
                FD_SET(client.fd, &write_set); // 写：只有发剩了才关心
            }
            if (client.fd > max_fd) {
                max_fd = client.fd;
            }
        }

        // 超时用 nullptr 表示一直阻塞；若传 timeval，Linux 会改写它，
        // 下一轮必须重新初始化。
        const int ready = select(max_fd + 1, &read_set, &write_set, nullptr, nullptr);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;   // 被信号打断，不是错误
            }
            std::perror("select");
            break;
        }

        // 1. 处理新连接：循环 accept 到 EAGAIN，避免边沿场景漏连接。
        if (FD_ISSET(listen_fd, &read_set)) {
            for (;;) {
                sockaddr_in peer{};
                socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
                const int conn_fd = accept4(
                    listen_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len,
                    SOCK_NONBLOCK | SOCK_CLOEXEC);
                if (conn_fd < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        break;
                    }
                    if (errno == EINTR) {
                        continue;
                    }
                    std::perror("accept4");
                    break;
                }

                // fd >= FD_SETSIZE 时 FD_SET 会越界写 fd_set，必须拒绝。
                if (conn_fd >= FD_SETSIZE ||
                    clients.size() >= static_cast<std::size_t>(kMaxClients)) {
                    std::cout << "[drop] fd=" << conn_fd
                              << " (FD_SETSIZE or client limit)\n";
                    close(conn_fd);
                    continue;
                }

                std::cout << "[accept] fd=" << conn_fd << " from "
                          << peer_to_string(peer) << '\n';
                clients.push_back(Client{.fd = conn_fd, .out = {}});
            }
        }

        // 2. 处理客户端读写。用下标遍历，关闭时把末尾元素换过来。
        for (std::size_t i = 0; i < clients.size();) {
            Client& client = clients[i];
            bool alive = true;

            if (FD_ISSET(client.fd, &read_set)) {
                char buf[4096];
                const ssize_t n = recv(client.fd, buf, sizeof(buf), 0);
                if (n > 0) {
                    client.out.append(buf, static_cast<std::size_t>(n)); // 收到数据，追加到发送缓冲
                    std::cout << "[recv] fd=" << client.fd << " " << n
                              << " bytes, out_buffer=" << client.out.size() << '\n';
                    alive = flush_client(client); // 尝试立刻发回去
                } else if (n == 0) {
                    std::cout << "[close] fd=" << client.fd << " peer closed\n";
                    alive = false; // 对端关闭
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    // select 说有数据，但可能已被处理或连接已断开，忽略即可。
                } else if (errno != EINTR) {
                    std::perror("recv");
                    alive = false;
                }
            }

            if (alive && FD_ISSET(client.fd, &write_set)) {
                alive = flush_client(client);
                if (!alive) {
                    std::cout << "[close] fd=" << client.fd << " send failed\n";
                }
            }

            if (!alive) {
                close(client.fd);
                clients[i] = std::move(clients.back());
                clients.pop_back();
                continue;   // 换过来的元素还没处理，不要 ++i
            }
            ++i;
        }
    }

    for (const Client& client : clients) {
        close(client.fd);
    }
    close(listen_fd);
    return kExitOk;
}
