# D13 任务：网络通信 I —— socket 与 epoll

> 预计 6 小时。概念 1.5h / 动手 3.5h / 笔记与 Git 1h。
> 环境：WSL2 Ubuntu 24.04 或 README 中的 VirtualBox 虚拟机，GCC 13+，GDB，strace。
> **必须在 Linux 下编译运行**：Windows 原生 MSVC 没有 POSIX socket API。
> 源码在 `base/days/d13-network-socket-epoll/code/`，构建目录统一用 `~/build/base`。

D11、D12 解决的是“多个线程怎样同时干活”。今天换一个维度：

> **多个客户端同时连进来，单线程怎么知道谁有数据可读？一次 `read` 到底能拿到多少字节？**

围绕这两个问题，完成六件事：

1. TCP / UDP 的连接建立与 socket API；
2. 字节序、地址结构与 `inet_pton` / `inet_ntop`；
3. 阻塞 vs 非阻塞，`select` / `poll` / `epoll` 的取舍；
4. `epoll` 的 LT / ET 模式与事件处理；
5. `SO_REUSEADDR`、`SIGPIPE`、部分读写、粘包 / 拆包；
6. 单线程 `epoll` TCP echo server（今日产出）。

> 说明：本日直接跳到总规划里的 D13，D07–D12 未完成的部分先跳过。

## 今日目标

- [ ] 能画出 TCP 客户端 / 服务端的 socket 调用时序，说清 `bind` / `listen` / `accept` 各自做什么
- [ ] 能写阻塞式 TCP echo server 与客户端，理解它为什么一次只能服务一个连接
- [ ] 会写 UDP 的 `recvfrom` / `sendto`，说清 UDP 与 TCP 在消息边界上的区别
- [ ] 能解释为什么网络字节序是大端，会正确使用 `htons` / `htonl` / `inet_pton`
- [ ] 会设置非阻塞 fd，能正确处理 `EAGAIN` / `EWOULDBLOCK` / `EINTR`
- [ ] 能说清 `select`、`poll`、`epoll` 的复杂度与适用场景
- [ ] 会使用 `epoll_create1` / `epoll_ctl` / `epoll_wait`，理解 LT 与 ET 的差别
- [ ] 能复现 `SO_REUSEADDR` 缺失导致的 `EADDRINUSE`，以及写已关闭连接触发的 `SIGPIPE`
- [ ] 能实现长度前缀协议，处理粘包、拆包和部分写
- [ ] 完成单线程 `epoll` echo server，100 个并发客户端无丢数据、无忙等，零警告

## 今日不碰

- 线程池 + `epoll` 组合、one loop per thread（D14）
- Reactor 框架、muduo / libuv / asio 源码
- TLS、HTTP / WebSocket、应用层协议设计
- 性能分析与压测报告（D14）
- IPv6、Unix domain socket、raw socket、多播
- 协程、`io_uring`（后续专项）

> 本目录的 `code/` 已经建好；所有练习文件放进去。
> 下面的命令如果没有特别说明，默认在 `base/days/d13-network-socket-epoll/code/` 下执行；CMake 命令在仓库根执行。
> 失败实验（`fail_*.cpp`）只用来记录错误，不进 CMake。
> 所有服务器监听端口可参数化，默认用 `9000`；测试一律连 `127.0.0.1`。

---

## 任务 1：从 socket 到 TCP 连接（约 60 min）

### 1.1 先读 man 手册

不要先背 API，先建立调用顺序：

```bash
man 2 socket
man 2 bind
man 2 listen
man 2 accept
man 2 connect
man 2 send
man 2 recv
```

在笔记里回答：

- `socket(AF_INET, SOCK_STREAM, 0)` 三个参数分别是什么？最后一个参数为什么通常写 `0`？
- 为什么服务端需要 `bind` + `listen` + `accept`，客户端只需要 `connect`？
- `listen` 的 `backlog` 限制的是什么队列？和“最大连接数”是一回事吗？
- `accept` 返回的是什么 fd？它和 `listen_fd` 是什么关系？
- `read` / `recv` 返回 `0`、`-1`、正数分别代表什么？

### 1.2 阻塞式 TCP echo server

在 `code/tcp_blocking_server.cpp` 中实现：

- 监听 `INADDR_ANY:9000`，端口允许 argv 覆盖；
- `socket` → `SO_REUSEADDR` → `bind` → `listen` → 循环 `accept`；
- 对每个连接循环 `recv`，把收到的字节原样 `send` 回去；
- 连接关闭（`recv` 返回 0）后 `close`，继续 `accept` 下一个；
- 用 `getpeername` + `inet_ntop` 打印客户端 IP 和端口；
- 所有系统调用失败都打印 `perror` 并返回非零，不要静默忽略。

要求：

- C++20，`-Wall -Wextra -Wpedantic -Wconversion -Werror` 零警告；
- `socklen_t`、`ssize_t` 与 `size_t` 之间需要显式转换时写 `static_cast`，不要靠关闭警告掩盖；
- 这一版**故意**是单连接阻塞模型，用来对照后面的 `epoll`。

### 1.3 TCP 客户端

在 `code/tcp_client.cpp` 中实现：

- 参数：`host port [message]`；
- `socket` → `connect` → `send` → `recv` → 打印回显 → `close`；
- `connect` 失败时打印 `perror`，并说明常见错误码含义（`ECONNREFUSED` 等）。

### 1.4 观测与实验

两个终端分别运行：

```bash
# 终端 1
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror \
    tcp_blocking_server.cpp -o /tmp/d13_blocking_server
/tmp/d13_blocking_server 9000

# 终端 2
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror \
    tcp_client.cpp -o /tmp/d13_client
/tmp/d13_client 127.0.0.1 9000 "hello"
```

依次观察并记录：

```bash
ss -ltnp | grep 9000        # 服务端 LISTEN 状态
ss -tnp | grep 9000         # 已建立的连接
strace -f -e trace=network -s 200 /tmp/d13_blocking_server 9000
```

实验：

1. 服务端运行后，开两个客户端（或两个 `nc`），第二个连接是否被立即处理？为什么？
2. 客户端连上后不发数据，服务端卡在哪一个系统调用？用 `strace` 或 `gdb` 验证。
3. 客户端 `Ctrl+C` 后，服务端 `recv` 返回什么？据此判断对端关闭。

```bash
# nc 可用时
nc 127.0.0.1 9000
```

> **要记录的结论：** `listen_fd` 只负责“接客”，`accept` 返回的新 fd 才是这条连接；阻塞 `accept` / `recv` 会让单线程服务端一次只能处理一个客户端。

---

## 任务 2：UDP 与字节序（约 50 min）

### 2.1 UDP echo

在 `code/udp_echo_server.cpp` 和 `code/udp_echo_client.cpp` 中实现：

- 服务端：`SOCK_DGRAM` → `bind` → 循环 `recvfrom` → `sendto`；
- 客户端：`SOCK_DGRAM`，`sendto` 后 `recvfrom`，打印对端地址；
- 不需要 `listen` / `accept`，也没有“连接”状态（`connect` 对 UDP 只是记录默认对端）。

实验并记录：

- 连续发三条 UDP 消息，服务端 `recvfrom` 是否可能一次收到多条？（对比 TCP）
- 发送超过缓冲区的大报文会怎样？`recvfrom` 的 `MSG_TRUNC` 提示了什么？
- UDP 丢包时客户端会知道吗？

### 2.2 字节序

在 `code/byte_order.cpp` 中：

- 打印主机字节序（判断小端 / 大端）；
- 打印 `htons(0x1234)`、`htonl(0x12345678)` 前后结果；
- 用 `memcpy` 或 `std::bit_cast` 把整数拆成字节，按地址顺序打印；
- 说明为什么端口必须用 `htons`，32 位长度字段必须用 `htonl`。

补充：

- 不要直接把 `struct` 原样 `send` 到网络：对齐和填充字节在不同平台上不一致；
- 协议字段应逐个序列化，或者用固定宽度整数 + `memcpy` 明确布局。

### 2.3 地址转换

在同一个文件或笔记里对比：

| 函数 | 作用 | 失败返回值 | 备注 |
|---|---|---|---|
| `inet_addr` | 字符串 → `in_addr` | `INADDR_NONE` | 无法区分 `255.255.255.255`，已不推荐 |
| `inet_pton` | 字符串 → 二进制 | `1` 成功 / `0` 格式错 / `-1` 系统错 | 首选 |
| `inet_ntop` | 二进制 → 字符串 | `nullptr` | 首选，需传入缓冲区大小 |

记录 `sockaddr_in` 各字段，并说明：

- `sin_family = AF_INET`；
- `sin_port = htons(port)`；
- `sin_addr.s_addr = htonl(INADDR_ANY)` 表示监听本机所有网卡；
- `sockaddr_storage` 用于容纳任意地址族，`accept` 时可传它再转换。

> **要记录的结论：** TCP 是字节流，UDP 是数据报；网络协议字段统一用大端，地址结构不能直接当网络报文发送。

---

## 任务 3：非阻塞 IO 与 epoll（约 80 min）

### 3.1 阻塞的代价与非阻塞 fd

在 `code/nonblocking_demo.cpp` 中做最小实验：

- 用 `fcntl(fd, F_GETFL)` + `fcntl(fd, F_SETFL, flags | O_NONBLOCK)` 设置非阻塞；
- 或在 `accept4` 时直接传 `SOCK_NONBLOCK | SOCK_CLOEXEC`；
- 对没有数据的非阻塞 fd 调用 `recv`，观察返回 `-1` 且 `errno == EAGAIN`（Linux 上 `EWOULDBLOCK` 同值）；
- 对没有新连接的非阻塞 `listen_fd` 调用 `accept`，同样观察 `EAGAIN`。

必须分清：

| 返回值 | 含义 | 处理 |
|---|---|---|
| `> 0` | 读到了字节 | 继续处理 |
| `0` | 对端有序关闭 | 关闭连接 |
| `-1` + `EAGAIN` / `EWOULDBLOCK` | 现在没数据，不是错误 | 等下一次事件 |
| `-1` + `EINTR` | 被信号打断 | 重试或检查退出标志 |
| `-1` + 其他 | 真错误 | 打印 `errno` 并关闭 |

### 3.2 select / poll / epoll 对比

先自己填表，再查证：

| 机制 | 能否突破 1024 fd | 每次调用是否拷贝整个集合 | 返回后如何找就绪 fd | 时间复杂度 | 适用场景 |
|---|---|---|---|---|---|
| `select` | 否（`FD_SETSIZE`） | 是 | 遍历 `fd_set` | O(n) | 少量 fd、跨平台 |
| `poll` | 是 | 是 | 遍历 `pollfd` 数组 | O(n) | 中等数量、语义简单 |
| `epoll` | 是 | 否（内核维护兴趣列表） | 直接返回就绪数组 | O(就绪数) | 大量连接、Linux |

要点：

- `epoll` 的内核结构是“兴趣列表 + 就绪列表”，`epoll_wait` 只返回就绪的 fd；
- `epoll` 的 fd 只在 `epoll_ctl` 时注册一次，不需要每次调用重复传入整个集合；
- `select` / `poll` 在 fd 很多但活跃很少时会做大量无效扫描。

### 3.3 epoll 最小骨架

在 `code/epoll_basic.cpp` 中只做“监听 + 接受连接 + 打印地址”，先不处理数据：

```cpp
int epfd = epoll_create1(EPOLL_CLOEXEC);
if (epfd < 0) { perror("epoll_create1"); return 1; }

epoll_event ev{};
ev.events = EPOLLIN;
ev.data.fd = listen_fd;
if (epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev) < 0) { /* ... */ }

epoll_event events[64];
int n = epoll_wait(epfd, events, 64, -1);
if (n < 0) {
    if (errno == EINTR) continue;
    perror("epoll_wait");
    break;
}
for (int i = 0; i < n; ++i) {
    if (events[i].data.fd == listen_fd) {
        // accept4(... SOCK_NONBLOCK | SOCK_CLOEXEC)
        // 把新 fd 注册进 epoll
    }
}
```

必须理解：

- `epoll_event.events` 是“关心的事件”，`epoll_wait` 返回时会被改写为“实际发生的事件”；
- 常用事件位：`EPOLLIN`、`EPOLLOUT`、`EPOLLRDHUP`、`EPOLLERR`、`EPOLLHUP`；
- `EPOLLERR` / `EPOLLHUP` 即使没注册也可能被报告，必须处理；
- `data` 是 `union`，可以存 `fd`，也可以存指针（后面用 `data.ptr` 指向连接对象）；
- 关闭 fd 前最好显式 `EPOLL_CTL_DEL`，不要依赖“close 自动移除”的隐式行为。

### 3.4 LT 与 ET 实验

在 `code/epoll_lt_et.cpp` 中实现同一个服务器，用命令行参数切换 LT / ET：

- LT（默认）：事件没处理完，下次 `epoll_wait` 还会继续通知；可以每次只读一小段；
- ET（`EPOLLET`）：只在状态变化时通知一次，**必须循环读到 `EAGAIN`**，否则剩余数据会一直躺在内核缓冲区里，不再触发事件。

复现步骤：

1. 客户端一次发送 1 MiB；
2. 服务端每次事件只 `recv` 1024 字节；
3. LT 模式下数据能慢慢读完；ET 模式下第二次事件不再到来，连接“卡死”；
4. 把 ET 版本改成 `while (true) { recv; if EAGAIN break; }`，确认恢复正常。

记录：

- ET 下 `accept` 也必须循环到 `EAGAIN`，否则会漏掉同一批新连接；
- 非阻塞是 ET 的前提；阻塞 fd + ET 会让事件循环卡在 `recv` 上；
- `EPOLLOUT` 几乎总是就绪，长期注册它会导致忙等，只在有数据要写时临时打开。

> **要记录的结论：** LT 是“没处理完就继续提醒”，ET 是“只提醒状态变化”；ET 必须配合非阻塞 fd 和“读到 `EAGAIN`”的循环。

---

## 任务 4：服务器健壮性细节（约 50 min）

### 4.1 SO_REUSEADDR

在 `code/fail_reuseaddr.cpp` 中：

- 不设置 `SO_REUSEADDR`，`bind` → `listen`，然后启动服务器；
- 客户端连接后主动关闭，让服务端进入 `TIME_WAIT`；
- 立即重启服务器，观察 `bind` 失败：`Address already in use (EADDRINUSE)`；
- 加上 `SO_REUSEADDR` 后再次重复，确认可以立即重启。

说明：

- `SO_REUSEADDR` 解决的是“端口处于 `TIME_WAIT` 时能否重新绑定”，不是“让两个进程同时监听同一端口”；
- Linux 上要多个进程同时监听同一端口，需要 `SO_REUSEPORT`；
- 用 `ss -tan state time-wait` 观察 `TIME_WAIT` 状态。

### 4.2 SIGPIPE

在 `code/fail_sigpipe.cpp` 中复现：

1. 服务端接受连接；
2. 客户端关闭连接；
3. 服务端连续两次 `send`；
4. 默认行为：第二次 `send` 触发 `SIGPIPE`，进程直接终止。

两种修复都要会：

```cpp
std::signal(SIGPIPE, SIG_IGN);              // 进程级忽略
send(fd, buf, len, MSG_NOSIGNAL);           // 单次调用不产生 SIGPIPE
```

忽略后 `send` 返回 `-1`，`errno == EPIPE`，再正常关闭连接。

> 注意：`write` 没有 `MSG_NOSIGNAL` 参数；要么全局忽略，要么用 `send`。

### 4.3 部分读与部分写

必须假设：

- `recv` 一次可能只读到半条消息，也可能读到多条消息；
- `send` 一次可能只写出一部分，返回值小于请求长度；
- 非阻塞 `send` 在发送缓冲区满时返回 `-1` / `EAGAIN`。

所以：

- 读方向：把数据追加到每连接的接收缓冲区，再交给协议解析器；
- 写方向：维护发送缓冲区，记录已发送偏移；没发完就注册 `EPOLLOUT`，下次继续；
- 不能写 `send(fd, buf, len, 0);` 后假设 `len` 字节都已发出。

### 4.4 accept 与 fd 限制

实验并记录：

- 非阻塞 `listen_fd` 上 `accept` 返回 `EAGAIN` 表示“这一批连接接完了”，不是错误；
- `accept` 返回 `ECONNABORTED` 时通常可以重试；
- 用 `ulimit -n` 查看 fd 上限；把上限调小（如 `ulimit -n 64`），开超过上限的客户端，观察 `accept` 返回 `EMFILE`；
- 说明 `EMFILE`（进程 fd 用尽）与 `ENFILE`（系统 fd 用尽）的区别；
- 简单处理：`accept` 失败时不要退出整个服务，记录日志并继续；进阶可预留一个空闲 fd，`EMFILE` 时关掉它、`accept` 后立刻 `close`，避免连接一直挂在队列里。

### 4.5 关闭与 fd 生命周期

- 用一个 RAII 的 `Fd` 类包装 fd：禁止拷贝、允许移动、析构 `close`；
- 每条连接的所有错误路径都要能走到关闭；
- 关闭前从 `epoll` 删除；
- 事件批次里可能包含“已经被前面的处理关闭”的 fd，处理每个事件前先确认连接仍存在。

> **要记录的结论：** 网络编程里“成功返回”不代表“全部完成”：`send` 可能只发一半，`recv` 可能只收一半；`SIGPIPE` 默认会直接杀进程。

---

## 任务 5：粘包 / 拆包与长度前缀协议（约 50 min）

### 5.1 先复现“粘包”

TCP 是字节流，没有消息边界。所谓“粘包”不是 TCP 的 bug，而是应用层没有定义边界。

在 `code/burst_client.cpp` 中：

- 连接后连续 `send` 三条小消息（例如 `"A"`、`"BB"`、`"CCC"`），中间不等待；
- 服务端每次 `recv` 打印实际收到的字节数和内容；
- 多次运行，观察是否出现“一次收到三条”或“一条被拆成两次”；
- 可对比 `TCP_NODELAY` 开关，但不要把它当成解决粘包的手段。

同时说明 UDP 为什么没有这个问题：每个数据报自带边界，但可能丢包、乱序。

### 5.2 定义帧格式

采用最简单的长度前缀：

```text
+----------------+----------------------+
| length: 4 字节 | payload: length 字节 |
+----------------+----------------------+
```

约定：

- `length` 只表示 payload 长度，不包括 4 字节头；
- `length` 用网络字节序（`htonl` / `ntohl`）；
- 设置上限（例如 1 MiB），超过就视为非法帧并关闭连接，防止恶意长度导致内存暴涨；
- 空 payload 是否合法由你决定，但要在注释和测试里写清楚。

### 5.3 增量解析器

在 `code/frame_codec.h` / `code/frame_codec.cpp` 中实现：

```cpp
class FrameCodec {
public:
    void append(const char* data, std::size_t len);   // 收到多少追加多少
    bool next(std::string& out);                      // 取出一条完整帧
    // 可选：bool has_error() const;
private:
    std::string buffer_;
};
```

要求：

- `append` 不假设一次是一条完整消息；
- `next` 在数据不足时返回 `false` 且不消费；
- 数据足够时取出一条，循环调用可以取出多条；
- 解析长度后先检查上限，再决定是否需要更多数据；
- 消费数据后可以 `erase` 前缀，也可以维护读偏移，后者在大缓冲下更高效。

测试（可以写成 `frame_codec_test.cpp`，不依赖测试框架，用 `assert`）：

1. 整帧一次输入；
2. 每个可能的切分点分两次输入；
3. 一次输入两帧；
4. 头部只到了一半；
5. 长度超过上限；
6. 空 payload。

### 5.4 带协议的 echo 客户端

在 `code/protocol_client.cpp` 中：

- 参数：`host port count`；
- 发送 `count` 条长度前缀消息，例如 `msg-0`、`msg-1`……；
- 接收并解析回显，校验每条内容与顺序；
- 统计发送 / 接收字节数，最后打印 `OK` 或第一处不一致。

> **要记录的结论：** 粘包 / 拆包的本质是“字节流没有边界”，解决方法是应用层协议；长度前缀 + 增量解析是最小可用方案。

---

## 任务 6：单线程 epoll TCP echo server（约 90 min，今日产出）

### 6.1 文件结构

建议拆成：

| 文件 | 内容 |
|---|---|
| `code/fd.h` | RAII `Fd` 类，move-only，析构 `close` |
| `code/frame_codec.h/.cpp` | 长度前缀增量解析 |
| `code/epoll_echo_server.cpp` | 事件循环、连接管理、echo 逻辑 |
| `code/protocol_client.cpp` | 任务 5 的客户端，用于验收 |

### 6.2 连接对象与状态

```cpp
struct Connection {
    int fd = -1;
    std::string in;       // 接收缓冲
    std::string out;      // 待发送缓冲
    std::size_t out_off = 0;
    bool want_write = false;
    std::string peer;     // "ip:port"，用于日志
};
```

- 用 `std::unordered_map<int, std::unique_ptr<Connection>>` 管理连接；
- `epoll_event.data.ptr` 指向 `Connection`，`listen_fd` 用 `data.fd` 或单独的哨兵区分；
- 关闭连接时先 `EPOLL_CTL_DEL`，再从 map 删除，最后 `close`；
- 不要在事件循环里持有指向已删除 `Connection` 的指针。

### 6.3 事件处理流程

启动：

1. 创建 `listen_fd`，设置 `SO_REUSEADDR`；
2. `bind` + `listen`；
3. 设为非阻塞，注册 `EPOLLIN`；
4. `epoll_create1(EPOLL_CLOEXEC)`。

`epoll_wait` 返回后逐个处理：

**listen_fd 可读**

- 循环 `accept4(..., SOCK_NONBLOCK | SOCK_CLOEXEC)` 直到 `EAGAIN`；
- 为每条连接创建 `Connection`，注册 `EPOLLIN | EPOLLRDHUP`；
- 打印客户端地址。

**连接可读（`EPOLLIN`）**

- 循环 `recv` 直到 `EAGAIN`（LT 可以只读一次，但建议统一读完）；
- `recv` 返回 `0`：对端关闭，走关闭流程；
- 把数据交给 `FrameCodec::append`；
- 循环 `next` 取出完整帧，把 payload 原样追加到 `out`；
- 尝试 flush；如果 `out` 还有剩余，注册 `EPOLLOUT`。

**连接可写（`EPOLLOUT`）**

- 从 `out_off` 开始 `send`，循环直到 `EAGAIN` 或写完；
- 写完后清空 `out`、`out_off = 0`、取消 `EPOLLOUT`；
- 取消时用 `EPOLL_CTL_MOD` 把事件改回 `EPOLLIN | EPOLLRDHUP`。

**`EPOLLRDHUP` / `EPOLLHUP` / `EPOLLERR`**

- 打印原因，关闭连接；
- `EPOLLERR` 可以用 `getsockopt(fd, SOL_SOCKET, SO_ERROR, ...)` 取具体错误；
- 同一批事件里后面的条目可能指向已关闭的连接，处理前检查 map。

**信号**

- `SIGPIPE` 忽略；
- `SIGINT` 设置 `volatile sig_atomic_t` 退出标志；
- `epoll_wait` 用 500 ms 超时检查标志，或者使用 `signalfd` / self-pipe（二选一，写清理由）；
- 退出时关闭所有连接和 fd。

### 6.4 验收要求

- 全程单线程：不创建 `std::thread`，不 `fork`；
- 100 个客户端并发发送，服务端逐条回显，内容与顺序正确；
- 空闲连接不会导致 CPU 忙等（`top` 观察）；
- `ulimit -n` 内可以正常接受连接，超过时记录错误但不崩溃；
- `-Wall -Wextra -Wpedantic -Wconversion -Werror` 零警告；
- 用 ASan 跑一遍：`-fsanitize=address,undefined -fno-omit-frame-pointer`；
- 用 `ss -tanp` 确认连接状态，用 `/proc/<pid>/fd` 确认 fd 没有泄漏。

启动示例：

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror -g -O0 \
    epoll_echo_server.cpp frame_codec.cpp -o /tmp/d13_epoll_server
/tmp/d13_epoll_server 9000
```

并发测试示例：

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror \
    protocol_client.cpp -o /tmp/d13_protocol_client

for i in $(seq 1 100); do
    /tmp/d13_protocol_client 127.0.0.1 9000 20 >"/tmp/d13_client_$i.log" 2>&1 &
done
wait
grep -L '^OK$' /tmp/d13_client_*.log
```

最后一条命令没有输出，说明所有客户端都通过。

### 6.5 CMake（可选，但建议）

文件创建后，在 `base/CMakeLists.txt` 中按现有风格加 target：

| target | 源文件 |
|---|---|
| `d13-blocking` | `tcp_blocking_server.cpp` |
| `d13-client` | `tcp_client.cpp` |
| `d13-udp` | `udp_echo_server.cpp` + `udp_echo_client.cpp`（或拆两个 target） |
| `d13-epoll` | `epoll_echo_server.cpp` + `frame_codec.cpp` |
| `d13-proto-client` | `protocol_client.cpp` + `frame_codec.cpp` |

要求：

- C++20 + `-Wall -Wextra -Wpedantic -Wconversion`；
- `fail_*.cpp`、`epoll_lt_et.cpp`、`nonblocking_demo.cpp` 按需决定是否进 CMake，失败实验一定不进；
- 这些 target 只能在 Linux 下构建，不要试图在 Windows 原生 CMake 下配置。

```bash
cmake -S ~/CPPLearn/base -B ~/build/base
cmake --build ~/build/base --target d13-epoll d13-proto-client -j"$(nproc)"
```

---

## 任务 7：观测与实验记录（约 30 min）

至少在笔记里留下以下观测：

```bash
ss -ltnp                       # 监听端口
ss -tanp                       # 所有 TCP 状态
ss -tan state time-wait       # TIME_WAIT
strace -f -e trace=network -s 200 ./server
lsof -i :9000                 # 或 /proc/<pid>/fd
top -p <pid>                  # 空闲时 CPU 应接近 0
ulimit -n                     # fd 上限
```

建议记录：

1. 阻塞服务器：第二个客户端连接后卡在哪里；
2. `EAGAIN` 实验：非阻塞 `accept` / `recv` 的实际返回值与 `errno`；
3. LT vs ET：1 MiB 数据、每次读 1024 字节时的差异；
4. 无 `SO_REUSEADDR` 重启的报错原文；
5. `SIGPIPE` 杀死进程的退出状态（`echo $?`，通常是 141）；
6. 粘包实验：一次 `recv` 收到多条消息的实际长度；
7. 长度前缀解析：每个切分点的测试结果；
8. 100 并发客户端：通过数量、fd 数量、CPU 占用；
9. `EMFILE` 实验的错误码与处理方式；
10. `ss` 中 `LISTEN`、`ESTAB`、`TIME-WAIT`、`CLOSE-WAIT` 的出现时机。

> 按 `AGENTS.md` 的约定，每个知识点和实验结论后加 `> **记忆点：**`，一句话写“区别、原因、判断方法”。

---

## 笔记要求

`note_task*.md` 或 `note.md` 至少覆盖：

- TCP / UDP 的调用时序对比；
- 阻塞 vs 非阻塞，`EAGAIN` / `EINTR` / `0` 的判定；
- `select` / `poll` / `epoll` 对比表；
- `epoll` 的注册、事件位、`data.ptr` 用法；
- LT / ET 的行为差异与正确写法；
- `SO_REUSEADDR` 与 `SIGPIPE` 的实测现象；
- 部分读 / 部分写与缓冲区设计；
- 粘包 / 拆包原因与长度前缀协议；
- 单线程 echo server 的结构图与状态机；
- `ss` / `strace` / `/proc` 的观测记录；
- 5 条以上易错点。

---

## 产出清单

- `code/tcp_blocking_server.cpp`、`tcp_client.cpp`；
- `code/udp_echo_server.cpp`、`udp_echo_client.cpp`；
- `code/byte_order.cpp`；
- `code/nonblocking_demo.cpp`；
- `code/epoll_basic.cpp`、`epoll_lt_et.cpp`；
- `code/fail_reuseaddr.cpp`、`fail_sigpipe.cpp`；
- `code/burst_client.cpp`；
- `code/frame_codec.h/.cpp`、`frame_codec_test.cpp`；
- `code/fd.h`；
- `code/epoll_echo_server.cpp`、`protocol_client.cpp`；
- 失败实验对应笔记中的报错原文；
- `note_task*.md` 或 `note.md`；
- 至少一次 Git 提交，提交信息 `d13: socket 与 epoll`。

## 验收标准

- [ ] 能画出 TCP 三次握手后的 `accept` 流程，说清 `listen_fd` 与新 fd 的区别；
- [ ] 能解释阻塞服务器为什么一次只能服务一个连接；
- [ ] 能写 UDP echo，并说清 UDP 与 TCP 在消息边界上的差异；
- [ ] 能正确使用 `htons` / `htonl` / `inet_pton` / `inet_ntop`；
- [ ] 能解释非阻塞 `recv` / `accept` 返回 `EAGAIN` 的含义；
- [ ] 能说清 `select` / `poll` / `epoll` 的复杂度差异；
- [ ] 能写出 `epoll_create1` / `epoll_ctl` / `epoll_wait` 的最小事件循环；
- [ ] 能复现 ET 模式不读到 `EAGAIN` 导致的数据停滞，并能修复；
- [ ] 能复现 `EADDRINUSE` 与 `SIGPIPE`，并给出正确修复；
- [ ] 能处理部分写：发送缓冲区、`EPOLLOUT`、写完取消；
- [ ] 能实现并测试长度前缀解析器，覆盖所有切分点；
- [ ] 单线程 echo server 通过 100 并发客户端测试，零警告，ASan 无报错；
- [ ] 笔记完成，包含实测输出和记忆点。

## 自测问题

1. `socket` / `bind` / `listen` / `accept` / `connect` 分别在客户端和服务端的哪一侧调用？
2. `listen_fd` 和 `accept` 返回的 fd 有什么区别？关闭 `listen_fd` 会怎样？
3. `backlog` 限制的是什么？满了之后客户端会看到什么现象？
4. `recv` 返回 `0`、`-1` 且 `errno == EAGAIN`、`-1` 且 `errno == EINTR` 分别代表什么？
5. TCP 和 UDP 在“消息边界”上的根本区别是什么？
6. 为什么端口要用 `htons`，32 位长度字段要用 `htonl`？主机是小端时会怎样？
7. `select` 的 1024 限制来自哪里？`epoll` 为什么没有这个问题？
8. LT 和 ET 的区别是什么？ET 模式下为什么必须循环读到 `EAGAIN`？
9. `EPOLLOUT` 为什么不能长期注册？正确做法是什么？
10. `SO_REUSEADDR` 解决什么问题？它和 `SO_REUSEPORT` 有什么区别？
11. 写一个已经被对端关闭的 socket，默认会发生什么？两种避免方式是什么？
12. `send` 返回值小于请求长度时，剩余数据怎么办？
13. 什么是粘包和拆包？长度前缀协议如何解决？
14. 为什么解析长度字段后要先检查上限？
15. 非阻塞 `accept` 在什么情况下返回 `EAGAIN`？`EMFILE` 应该怎么处理？
16. 事件批次中前面的连接被关闭后，后面的同 fd 事件还能直接处理吗？为什么？

## 完成后

告诉我「D13 完成」，并附上：

- `cmake --build` 或 `g++` 的完整输出（确认零警告）；
- 阻塞服务器、UDP、LT/ET、`SO_REUSEADDR`、`SIGPIPE` 的实测输出；
- 粘包实验中一次 `recv` 收到多帧的实际字节数；
- 100 并发客户端的通过统计与 `ss` / `top` 观测；
- `note_task*.md` 或 `note.md`；
- `git log --oneline --graph`。

我会重点检查：`epoll` 事件是否处理了 `EPOLLERR` / `EPOLLHUP` / `EPOLLRDHUP`，ET 是否正确读到 `EAGAIN`，部分写是否有发送缓冲区，关闭路径是否会用到已释放的 `Connection`。确认后再进入 D14（线程池 + epoll 服务器 + 性能分析）。
