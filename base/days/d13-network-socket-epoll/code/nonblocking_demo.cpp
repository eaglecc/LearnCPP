// 非阻塞 fd 最小实验（D13 任务 3.1）
//
// 目标：
//   1. 用 fcntl(F_GETFL/F_SETFL) 设置 O_NONBLOCK；
//   2. 对没有新连接的非阻塞 listen_fd 调 accept，观察 EAGAIN；
//   3. 对没有数据的非阻塞 conn_fd 调 recv，观察 EAGAIN；
//   4. 对端关闭后，recv 返回 0。

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

namespace {

constexpr int kExitOk = 0;
constexpr int kExitErr = 1;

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

void print_errno_result(const char* what, int result) {
    if (result < 0) {
        std::cout << what << " -> -1, errno=" << errno
                  << " (" << std::strerror(errno) << ")\n";
    } else {
        std::cout << what << " -> " << result << '\n';
    }
}

}  // namespace

int main() {
    // 监听 127.0.0.1 的临时端口，方便在同一进程里模拟客户端。
    const int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket listen");
        return kExitErr;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;   // 让内核分配临时端口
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

    sockaddr_in local{};
    socklen_t local_len = static_cast<socklen_t>(sizeof(local));
    if (getsockname(listen_fd, reinterpret_cast<sockaddr*>(&local), &local_len) < 0) {
        perror("getsockname");
        close(listen_fd);
        return kExitErr;
    }
    const std::uint16_t port = ntohs(local.sin_port);
    std::cout << "listen_fd=" << listen_fd << ", port=" << port << '\n';

    if (!set_nonblocking(listen_fd)) {
        close(listen_fd);
        return kExitErr;
    }

    // 1. 没有待处理连接时，非阻塞 accept 返回 EAGAIN。
    std::cout << "EAGAIN == EWOULDBLOCK: " << (EAGAIN == EWOULDBLOCK) << '\n';
    print_errno_result("accept on empty nonblocking listen_fd", accept(listen_fd, nullptr, nullptr));

    // 2. 用一个阻塞客户端连上来，再 accept 出 conn_fd。
    const int client_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (client_fd < 0) {
        perror("socket client");
        close(listen_fd);
        return kExitErr;
    }
    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    server.sin_port = htons(port);
    if (connect(client_fd, reinterpret_cast<const sockaddr*>(&server),
                static_cast<socklen_t>(sizeof(server))) < 0) {
        perror("connect");
        close(client_fd);
        close(listen_fd);
        return kExitErr;
    }

    const int conn_fd = accept(listen_fd, nullptr, nullptr);
    if (conn_fd < 0) {
        perror("accept");
        close(client_fd);
        close(listen_fd);
        return kExitErr;
    }
    std::cout << "accepted conn_fd=" << conn_fd << '\n';

    // Linux 上 accept 返回的新 fd 不继承 listen_fd 的 O_NONBLOCK，需要单独设置。
    if (!set_nonblocking(conn_fd)) {
        close(conn_fd);
        close(client_fd);
        close(listen_fd);
        return kExitErr;
    }

    // 3. 没有数据时，非阻塞 recv 返回 EAGAIN。
    char buf[64];
    print_errno_result("recv on nonblocking conn_fd with no data",
                       static_cast<int>(recv(conn_fd, buf, sizeof(buf), 0)));

    // 4. 有数据时正常读到；对端关闭后 recv 返回 0。
    const char msg[] = "hi";
    if (send(client_fd, msg, sizeof(msg) - 1, 0) < 0) {
        perror("send");
    }
    const ssize_t got = recv(conn_fd, buf, sizeof(buf), 0);
    if (got > 0) {
        std::cout << "recv after client sent -> " << got << " bytes: "
                  << std::string(buf, static_cast<std::size_t>(got)) << '\n';
    } else {
        print_errno_result("recv after client sent", static_cast<int>(got));
    }

    close(client_fd);

    ssize_t eof = -1;
    for (int i = 0; i < 100; ++i) {
        eof = recv(conn_fd, buf, sizeof(buf), 0);
        if (eof == 0 || (eof < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
            break;
        }
        usleep(1000);   // 等 FIN 到达，最多约 100 ms
    }
    if (eof == 0) {
        std::cout << "recv after client close -> 0 (EOF / 对端关闭)\n";
    } else {
        print_errno_result("recv after client close", static_cast<int>(eof));
    }

    close(conn_fd);
    close(listen_fd);
    return kExitOk;
}
