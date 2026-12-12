// UDP echo server（D13 任务 2.1）
//
// 用法：./udp_echo_server [port]
//
// 流程：socket(SOCK_DGRAM) → bind → 循环 recvfrom → sendto 原样回发。
// UDP 没有 listen/accept，也没有连接状态；sendto 必须带上对端地址。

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
// IPv4 UDP 最大载荷：65535 - 20（IP 头）- 8（UDP 头）= 65507。
// 缓冲区取 65535，保证不会截断合法数据报。
constexpr std::size_t kBufSize = 65535;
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

// 把 recvfrom 拿到的 IPv4 地址格式化成 "ip:port"。
std::string peer_to_string(const sockaddr_in& peer) {
    char ip[INET_ADDRSTRLEN] = {};
    if (inet_ntop(AF_INET, &peer.sin_addr, ip, static_cast<socklen_t>(sizeof(ip))) == nullptr) {
        return "<unknown>";
    }
    return std::string(ip) + ":" + std::to_string(ntohs(peer.sin_port));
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

    const int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        perror("socket");
        return kExitErr;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(sockfd, reinterpret_cast<const sockaddr*>(&addr),
             static_cast<socklen_t>(sizeof(addr))) < 0) {
        perror("bind");
        close(sockfd);
        return kExitErr;
    }

    std::cout << "udp echo server bound to 0.0.0.0:" << port << '\n';
    std::cout.flush();

    char buf[kBufSize];
    while (true) {
        sockaddr_in peer{};
        socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
        const ssize_t n = recvfrom(sockfd, buf, sizeof(buf), 0,
                                   reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("recvfrom");
            // UDP 的 ICMP 错误（如 ECONNREFUSED）只影响某次收发，不应退出服务；
            // fd 本身失效才退出。
            if (errno == EBADF || errno == ENOTSOCK) {
                break;
            }
            continue;
        }

        std::cout << "datagram: " << n << " bytes from " << peer_to_string(peer) << '\n';
        std::cout.flush();

        // UDP 是数据报：一个 sendto 对应一个数据报，要么整条发出，要么失败，
        // 不存在 TCP 那种“部分写后继续发剩余部分”的语义。
        const ssize_t sent = sendto(sockfd, buf, static_cast<std::size_t>(n), 0,
                                    reinterpret_cast<const sockaddr*>(&peer), peer_len);
        if (sent < 0) {
            perror("sendto");
            continue;
        }
        if (sent != n) {
            std::cerr << "sendto: sent " << sent << " of " << n << " bytes\n";
        }
    }

    close(sockfd);
    return kExitOk;
}
