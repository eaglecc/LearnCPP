// UDP echo client（D13 任务 2.1）
//
// 用法：./udp_client host port [message]
//
// 流程：socket(SOCK_DGRAM) → sendto → recvfrom → 打印回显和对端地址 → close。
// UDP 不建立连接：这里不调用 connect，直接 sendto 指定目标地址。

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

// IPv4 UDP 最大载荷：65535 - 20（IP 头）- 8（UDP 头）。
constexpr std::size_t kMaxUdpPayload = 65507;
constexpr std::size_t kBufSize = 65535;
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
    if (message.size() > kMaxUdpPayload) {
        std::cerr << "message too large for a single IPv4 UDP datagram: "
                  << message.size() << " > " << kMaxUdpPayload << " bytes\n";
        return kExitErr;
    }

    const int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0) {
        perror("socket");
        return kExitErr;
    }

    // 目标（服务端）地址。
    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_port = htons(static_cast<uint16_t>(port));

    const int pton = inet_pton(AF_INET, host, &server.sin_addr);
    if (pton != 1) {
        if (pton == 0) {
            std::cerr << "invalid IPv4 address: " << host << '\n';
        } else {
            perror("inet_pton");
        }
        close(sockfd);
        return kExitErr;
    }

    // UDP 是数据报：一次 sendto 发送一个完整数据报，不循环发送“剩余部分”。
    const ssize_t sent = sendto(sockfd, message.data(), message.size(), 0,
                                reinterpret_cast<const sockaddr*>(&server),
                                static_cast<socklen_t>(sizeof(server)));
    if (sent < 0) {
        const int err = errno;
        perror("sendto");
        if (err == EMSGSIZE) {
            std::cerr << "  EMSGSIZE: 数据报超过链路或协议允许的最大长度\n";
        }
        close(sockfd);
        return kExitErr;
    }
    if (static_cast<std::size_t>(sent) != message.size()) {
        std::cerr << "sendto: sent " << sent << " of " << message.size() << " bytes\n";
        close(sockfd);
        return kExitErr;
    }

    // 一次 recvfrom 接收一个数据报；UDP 保留消息边界，
    // 但可能丢包，所以这里可能永远等不到回显。
    sockaddr_in peer{};
    socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
    char buf[kBufSize];
    ssize_t n = -1;
    do {
        n = recvfrom(sockfd, buf, sizeof(buf), 0,
                     reinterpret_cast<sockaddr*>(&peer), &peer_len);
    } while (n < 0 && errno == EINTR);

    if (n < 0) {
        perror("recvfrom");
        close(sockfd);
        return kExitErr;
    }

    // UDP 中 recvfrom 返回 0 表示“收到一个 0 长度数据报”，不是对端关闭。
    const std::string echoed(buf, static_cast<std::size_t>(n));
    std::cout << "sent: " << message.size() << " bytes\n";
    std::cout << "echo: " << echoed << "\n";
    std::cout << "server: " << peer_to_string(peer) << '\n';

    close(sockfd);
    return (echoed == message) ? kExitOk : kExitErr;
}
