// 阻塞式 TCP echo client（D13 任务 1.3）
//
// 用法：./tcp_client host port [message]
//   host    IPv4 点分十进制地址，如 127.0.0.1（本任务不做 DNS 解析）
//   port    1-65535
//   message 要发送的文本，默认 "hello"
//
// 流程：socket → connect → send_all → recv 到收全回显 → 打印 → close。

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

constexpr std::size_t kBufSize = 4096;
constexpr const char* kDefaultMessage = "hello";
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

// connect 失败时补充常见 errno 的含义。
void explain_connect_error(int err) {
    switch (err) {
        case ECONNREFUSED:
            std::cerr << "  ECONNREFUSED: 目标地址和端口上没有进程监听\n";
            break;
        case ETIMEDOUT:
            std::cerr << "  ETIMEDOUT: 连接超时，可能被防火墙丢弃或网络不通\n";
            break;
        case ENETUNREACH:
            std::cerr << "  ENETUNREACH: 网络不可达，检查路由\n";
            break;
        case EHOSTUNREACH:
            std::cerr << "  EHOSTUNREACH: 主机不可达\n";
            break;
        case EADDRNOTAVAIL:
            std::cerr << "  EADDRNOTAVAIL: 本地地址或临时端口不可用\n";
            break;
        default:
            break;
    }
}

// send 可能只写出一部分，循环直到 len 字节全部发出。
// MSG_NOSIGNAL：服务端先关闭时返回 EPIPE，而不是触发 SIGPIPE 杀掉进程。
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
        if (n == 0) {
            std::cerr << "send: 写出 0 字节，放弃发送\n";
            return false;
        }
        off += static_cast<std::size_t>(n);
    }
    return true;
}

}  // namespace

int main(int argc, char* argv[]) {
    if (argc < 3 || argc > 4) {
        std::cerr << "usage: " << argv[0] << " host port [message]\n"
                  << "  host    IPv4 address, e.g. 127.0.0.1\n"
                  << "  port    1-65535\n"
                  << "  message text to send, default \"" << kDefaultMessage << "\"\n";
        return kExitErr;
    }

    const char* host = argv[1];
    const int port = parse_port(argv[2]);
    if (port < 0) {
        std::cerr << "invalid port: " << argv[2] << " (expect 1-65535)\n";
        return kExitErr;
    }
    const std::string message = (argc == 4) ? argv[3] : kDefaultMessage;

    const int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        perror("socket");
        return kExitErr;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));

    const int pton = inet_pton(AF_INET, host, &addr.sin_addr);
    if (pton != 1) {
        if (pton == 0) {
            std::cerr << "invalid IPv4 address: " << host << '\n';
        } else {
            perror("inet_pton");
        }
        close(sockfd);
        return kExitErr;
    }

    if (connect(sockfd, reinterpret_cast<const sockaddr*>(&addr),
                static_cast<socklen_t>(sizeof(addr))) < 0) {
        const int err = errno;
        perror("connect");
        explain_connect_error(err);
        close(sockfd);
        return kExitErr;
    }

    if (!send_all(sockfd, message.data(), message.size())) {
        close(sockfd);
        return kExitErr;
    }

    // echo server 会原样回发 message.size() 字节；收满就停，
    // 不能一直 recv 到 0，因为服务端要等客户端关闭才会关闭连接。
    std::string echoed;
    char buf[kBufSize];
    while (echoed.size() < message.size()) {
        const std::size_t want = std::min(sizeof(buf), message.size() - echoed.size());
        const ssize_t n = recv(sockfd, buf, want, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("recv");
            close(sockfd);
            return kExitErr;
        }
        if (n == 0) {
            std::cerr << "connection closed after " << echoed.size()
                      << " of " << message.size() << " echoed bytes\n";
            break;
        }
        echoed.append(buf, static_cast<std::size_t>(n));
    }

    std::cout << "sent: " << message.size() << " bytes\n";
    std::cout << "echo: " << echoed << '\n';

    close(sockfd);
    return (echoed == message) ? kExitOk : kExitErr;
}
