# D13 任务 1：从 socket 到 TCP 连接

> 环境：WSL2 Ubuntu 24.04，g++ 13.3.0，strace。
> 代码目录：[code/](code/)，源码 [tcp_blocking_server.cpp](code/tcp_blocking_server.cpp)、[tcp_client.cpp](code/tcp_client.cpp)。
> 本笔记覆盖任务 1.1（API 语义）、1.2（阻塞式 echo server）、1.3（客户端）与 1.4（观测实验）；标“实测”的内容均来自本机编译、运行、`strace` 和 `/proc`。

## 0. 速查

- 服务端时序：`socket` → `setsockopt(SO_REUSEADDR)` → `bind` → `listen` → `accept` → `recv`/`send` → `close(conn_fd)`。
- 客户端时序：`socket` → `connect` → `send`/`recv` → `close`。
- `listen_fd` 只负责接受连接，`accept` 返回的 `conn_fd` 才是具体连接。
- `backlog` 限制“已完成握手、等待 `accept`”的队列长度，不是最大连接数。
- `recv` 返回值：`> 0` 字节数，`0` 对端关闭，`-1` 看 `errno`。

> **记忆点：** 服务端比客户端多出 `bind`/`listen`/`accept` 三步，本质是“占地址、转被动、从队列领连接”；`listen_fd` 和 `conn_fd` 是两条独立的 fd。

## 1. 任务 1.1：man 手册与 API 语义

### 1.1 `socket(AF_INET, SOCK_STREAM, 0)` 的三个参数

`int socket(int domain, int type, int protocol)`：

| 参数 | 值 | 含义 |
|---|---|---|
| `domain` | `AF_INET` | IPv4 地址族 |
| `type` | `SOCK_STREAM` | 面向连接、可靠、有序的字节流（TCP） |
| `protocol` | `0` | 由前两个参数决定默认协议；IPv4 + 字节流即 TCP |

实测 `strace` 第一行：

```text
socket(AF_INET, SOCK_STREAM, IPPROTO_IP) = 3
```

第三个参数写 `0`，`strace` 按数值把它解码成 `IPPROTO_IP`；内核对 `AF_INET + SOCK_STREAM + 0` 的选择是 TCP，而不是“用了 IP 协议”。也可以显式写 `IPPROTO_TCP`，效果相同。

> **记忆点：** `AF_INET + SOCK_STREAM` 已经确定了 TCP，第三个参数写 `0` 表示“用默认协议”；`strace` 显示 `IPPROTO_IP` 只是数值 0 的名字。

### 1.2 服务端为什么需要 bind + listen + accept，客户端只要 connect

- `bind`：把 `socket` 创建的空壳绑定到本地 `IP:port`，解决“在哪个地址接客”。实测绑定的是 `0.0.0.0:19003`，即所有网卡。
- `listen`：把主动 socket 变成被动监听 socket，通知内核可以接受连接；此时连接可以进入队列。
- `accept`：从内核的已完成连接队列里取出一条，返回一条**新的**已连接 socket。
- `connect`：客户端不需要固定端口，内核在 `connect` 时分配临时端口（ephemeral port），并发送 SYN 发起三次握手。

关键点：三次握手由内核完成，服务端进程必须显式 `accept` 才能拿到这条连接对应的 fd。

> **记忆点：** `bind` 是“占坑”、`listen` 是“开张”、`accept` 是“从队列领人”；客户端由内核在 `connect` 时分配临时端口，所以不用 `bind`。

### 1.3 `listen` 的 backlog 限制什么

`man 2 listen` 的原文：

```text
The backlog argument defines the maximum length to which the queue of pending
connections for sockfd may grow.
```

Linux 2.2 之后，TCP 的 `backlog` 具体指**已完成三次握手、等待 `accept`** 的队列长度；未完成握手的请求由另一个队列控制（`/proc/sys/net/ipv4/tcp_max_syn_backlog`）。

- 不是“最大连接数”：连接一旦被 `accept` 取走就离开队列，服务中的连接数可以远超 `backlog`。
- `backlog` 超过 `/proc/sys/net/core/somaxconn` 会被静默截断，本机默认 4096。
- 队列满时，客户端可能收到 `ECONNREFUSED`，也可能 SYN 被忽略后由客户端重传。

实测：代码里传 `SOMAXCONN`，`strace` 看到的是 `listen(3, 4096)`，说明内核把它截到了 `somaxconn`。

> **记忆点：** `backlog` 是“已握手、等 `accept`”的队列上限，不是连接总数；超过 `somaxconn` 会被截断，队列满了新连接会被拒绝或靠重传。

### 1.4 `accept` 返回的是什么 fd

`man 2 accept` 的原文：

```text
It extracts the first connection request on the queue of pending connections
for the listening socket, sockfd, creates a new connected socket, and returns
a new file descriptor referring to that socket. The newly created socket is
not in the listening state. The original socket sockfd is unaffected by this
call.
```

实测同一个进程里：

```text
socket(...) = 3
accept(3, NULL, NULL) = 4
getpeername(4, {sa_family=AF_INET, sin_port=htons(60490), sin_addr=inet_addr("127.0.0.1")}, [16]) = 0
```

- `listen_fd = 3` 只负责接受新连接，不传输数据；
- `conn_fd = 4` 是这条连接专用的已连接 socket，后续 `recv`/`send` 都用它；
- `close(conn_fd)` 只关闭这一条连接，`listen_fd` 继续工作；
- `close(listen_fd)` 会停止接受新连接，但已建立的连接有各自的 fd，仍可继续通信。

> **记忆点：** `listen_fd` 是“接客的门”，`conn_fd` 是“这一单的专线”；两者独立关闭，关掉门不影响已经进店的客人。

### 1.5 `read` / `recv` 返回值的含义

| 返回值 | `errno` | 含义 | 处理 |
|---|---|---|---|
| `> 0` | — | 实际读到的字节数，可能小于请求长度（部分读） | 继续处理/继续读 |
| `0` | — | 对端有序关闭（收到 FIN），不会再收到数据 | 关闭连接 |
| `-1` | `EINTR` | 被信号打断 | 重试 |
| `-1` | `EAGAIN` / `EWOULDBLOCK` | 非阻塞 fd 当前无数据，不是错误 | 等下一次事件 |
| `-1` | 其他 | 真错误 | 打印 `errno` 并关闭 |

阻塞 fd 上不会返回 `EAGAIN`，没数据时就停在 `recv` 里；本任务的服务端正是靠这一点实现“一条连接服务完再接受下一条”。

> **记忆点：** `0` 是对端关闭而不是错误；`-1` 必须先看 `errno`，只有 `EINTR` 重试、`EAGAIN` 等下次，其他才关连接。

### 1.6 常用 socket 函数详解

**通用约定**

- 成功时返回 `0`、fd 或字节数；失败返回 `-1` 并设置 `errno`。
- `socklen_t` 是地址结构长度的类型（通常是 32 位无符号）；和 `size_t` 互相转换时写 `static_cast`。
- 地址参数类型都是 `struct sockaddr*`，实际传的是 `sockaddr_in`，用 `reinterpret_cast` 转换。
- “值参数”的 `addrlen` 直接传 `sizeof(...)`；“值-结果参数”的 `addrlen` 传指针，调用前写缓冲区大小，返回后内核改成实际大小。

#### `socket`：创建一个 socket

```cpp
#include <sys/socket.h>
int socket(int domain, int type, int protocol);
```

**作用**：在内核创建一个 socket 对象，返回引用它的文件描述符。此时 socket 还没有本地地址、没有对端、没有连接，只是一个“空壳”。返回的 fd 是进程内当前最小的可用 fd。

**参数**

| 参数 | 含义 | 本任务的选择 |
|---|---|---|
| `domain` | 协议族 / 地址族 | `AF_INET`：IPv4；也可 `AF_INET6`、`AF_UNIX` |
| `type` | 通信语义 | `SOCK_STREAM`：有序、可靠、双向、面向连接的字节流（TCP）；`SOCK_DGRAM` 是数据报（UDP） |
| `protocol` | 具体协议 | `0`：由前两个参数决定默认协议；IPv4 + 字节流即 TCP，也可显式写 `IPPROTO_TCP` |

`type` 从 Linux 2.6.27 起还可以按位或上 `SOCK_NONBLOCK`、`SOCK_CLOEXEC`，创建时直接带非阻塞 / 执行时关闭标志。

**返回值**

- 成功：非负 fd；
- 失败：`-1`，常见 `EAFNOSUPPORT`（地址族不支持）、`EPROTONOSUPPORT`（协议不支持）、`EMFILE`/`ENFILE`（fd 用尽）、`ENOBUFS`/`ENOMEM`（内存不足）。

**本任务**：`socket(AF_INET, SOCK_STREAM, 0)`。实测 `strace` 显示为 `socket(AF_INET, SOCK_STREAM, IPPROTO_IP)`，这是把数值 `0` 解码成 `IPPROTO_IP` 的名字，不代表内核真的走“IP 协议”。

> **记忆点：** `socket` 只创建空壳，不绑定地址也不连接；第三个参数 `0` 表示“按地址族和类型选默认协议”，所以 `AF_INET + SOCK_STREAM + 0` 就是 TCP。

#### `setsockopt`：设置 socket 选项

```cpp
int setsockopt(int sockfd, int level, int optname,
               const void* optval, socklen_t optlen);
```

**作用**：修改一个已创建 socket 的行为选项。选项按“协议层 + 选项名”两级定位，和创建、绑定、连接是独立步骤。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 要设置选项的 socket fd |
| `level` | 选项所属协议层：`SOL_SOCKET` 表示通用 socket 层；`IPPROTO_TCP` 表示 TCP 层（如 `TCP_NODELAY`）；`IPPROTO_IP` 表示 IP 层 |
| `optname` | 选项名，本任务用 `SO_REUSEADDR` |
| `optval` | 指向选项值的指针，类型是 `void*`；大多数 socket 层选项的值是 `int`，布尔选项非零表示开启、零表示关闭 |
| `optlen` | `optval` 指向数据的字节数，通常 `sizeof(int)` |

典型写法：

```cpp
int yes = 1;
if (setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR,
               &yes, static_cast<socklen_t>(sizeof(yes))) < 0) {
    perror("setsockopt(SO_REUSEADDR)");
}
```

**返回值**：成功 `0`（标准选项）；失败 `-1`，常见 `EBADF`、`EFAULT`（`optval` 非法）、`EINVAL`、`ENOPROTOOPT`（选项不存在）、`ENOTSOCK`。

**本任务为什么在 `bind` 前设 `SO_REUSEADDR`**

TCP 连接由服务端主动关闭（或客户端先关、服务端跟着关）后，本地 `IP:port` 可能在一段时间内处于 `TIME_WAIT`。没有 `SO_REUSEADDR` 时，新的 socket 再 `bind` 同一端口会得到 `EADDRINUSE`，表现为“服务器刚重启就起不来”。设置后内核允许在 `TIME_WAIT` 期间重新绑定。

注意区分：

- `SO_REUSEADDR`：解决 `TIME_WAIT` 期间能否重新 `bind`；
- `SO_REUSEPORT`：才允许**多个进程 / 多个 socket 同时监听同一个端口**，做负载分担；
- `SO_RCVBUF` / `SO_SNDBUF`：调整收发缓冲区大小，会影响吞吐和内存占用。

> **记忆点：** `setsockopt` 靠“协议层 + 选项名”定位选项，值统一用 `void*` + 长度传入；`SO_REUSEADDR` 是“`TIME_WAIT` 后能否重绑”，`SO_REUSEPORT` 才是“多个进程一起监听”。

#### `bind`：绑定本地地址

```cpp
#include <sys/socket.h>
int bind(int sockfd, const struct sockaddr* addr, socklen_t addrlen);
```

**作用**：给 socket 指定本地协议地址。对 `AF_INET` 来说就是 `IP:port`。服务端必须在 `listen` 前 `bind`，否则 `listen` 会由内核随机分配一个临时端口，客户端不知道连哪里。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 已创建但尚未绑定的 socket fd |
| `addr` | 本地地址，实际指向 `sockaddr_in`，需要转换指针类型 |
| `addrlen` | 地址结构的字节数，`static_cast<socklen_t>(sizeof(sockaddr_in))` |

`sockaddr_in` 的关键字段：

```cpp
sockaddr_in addr{};
addr.sin_family = AF_INET;
addr.sin_addr.s_addr = htonl(INADDR_ANY);   // 0.0.0.0：本机所有网卡
addr.sin_port = htons(port);                // 端口必须是网络字节序
bind(fd, reinterpret_cast<const sockaddr*>(&addr),
     static_cast<socklen_t>(sizeof(addr)));
```

- `INADDR_ANY`（`0.0.0.0`）：接受发往本机任意网卡、任意 IP 的连接；
- 想只监听某个网卡，就把 `sin_addr` 设成该网卡的具体 IP；
- `sin_port = 0`：让内核分配一个临时端口，之后可以用 `getsockname` 查出来（客户端常见做法）。

**返回值**：成功 `0`；失败 `-1`，常见 `EADDRINUSE`（地址/端口已被占用）、`EADDRNOTAVAIL`（地址不属于本机）、`EACCES`（绑定 1024 以下特权端口但没有权限）、`EINVAL`（已绑定过或参数非法）、`EBADF`、`ENOTSOCK`。

> **记忆点：** `bind` 只负责“占地址”，端口和地址都要先转网络字节序；`INADDR_ANY` 是监听所有网卡，端口写 `0` 则是让内核分配临时端口。

#### `listen`：转为被动监听

```cpp
int listen(int sockfd, int backlog);
```

**作用**：把主动 socket 标记为被动 socket，使其可以接受连接请求。调用后 socket 进入 `LISTEN` 状态（`ss -ltn` 可以看到），内核开始把完成三次握手的连接放进待 `accept` 队列。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 已 `bind` 的 `SOCK_STREAM` 或 `SOCK_SEQPACKET` socket |
| `backlog` | 已完成握手、等待 `accept` 的连接队列长度上限 |

`backlog` 的准确含义（`man 2 listen`）：

- Linux 2.2 起，TCP 的 `backlog` 指**已完成三次握手、等待 `accept`** 的队列长度，不是“最大连接数”；
- 未完成握手的请求由另一个队列控制，上限在 `/proc/sys/net/ipv4/tcp_max_syn_backlog`；
- 传入值超过 `/proc/sys/net/core/somaxconn` 会被静默截断，本机默认 4096；
- 队列满时，客户端可能收到 `ECONNREFUSED`，也可能 SYN 被忽略后由客户端重传。

**返回值**：成功 `0`；失败 `-1`，常见 `EADDRINUSE`（已有 socket 在同一端口监听）、`EBADF`、`ENOTSOCK`、`EOPNOTSUPP`（socket 类型不支持监听）。

**本任务**：传 `SOMAXCONN`，实测 `strace` 看到 `listen(3, 4096)`，说明被 `somaxconn` 截成了 4096。

> **记忆点：** `listen` 是“开张”，只对 `SOCK_STREAM`/`SOCK_SEQPACKET` 有效；`backlog` 限的是“已握手、等 `accept`”的队列，不是连接总数。

#### `accept`：取出一个已完成连接

```cpp
int accept(int sockfd, struct sockaddr* addr, socklen_t* addrlen);
```

**作用**：从监听 socket 的已完成连接队列中取出第一个连接，创建一个**新的已连接 socket**，并返回引用它的新 fd。原来的 `listen_fd` 仍处于监听状态，继续接受后续连接。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 监听 socket（`listen_fd`），不是已连接 fd |
| `addr` | 可选，用来接收对端地址；不关心时传 `NULL` |
| `addrlen` | 值-结果参数：调用前写 `addr` 缓冲区大小，返回后变成对端地址实际大小；`addr` 为 `NULL` 时它也应传 `NULL` |

如果 `addr` 缓冲区太小，地址会被截断，`addrlen` 返回的值会大于传入值。本任务在 `accept` 后单独调用 `getpeername`，所以这里传 `NULL, NULL`。

**阻塞行为**

- 队列为空且 `listen_fd` 是阻塞模式：`accept` 一直睡到有新连接；
- `listen_fd` 是非阻塞模式：立即返回 `-1`，`errno == EAGAIN` / `EWOULDBLOCK`（任务 3 会用到）。

**返回值**

- 成功：新的已连接 fd（非负），它**不处于监听状态**，后续 `recv`/`send` 都用它；
- 失败：`-1`，常见 `EINTR`（被信号打断）、`ECONNABORTED`（连接在 accept 前被中止）、`EMFILE`（进程 fd 用尽）、`ENFILE`（系统 fd 用尽）、`ENOBUFS`/`ENOMEM`、`EPERM`（防火墙拦截）、`EPROTO`。

Linux 的另一个细节：`accept` 返回的新 socket **不会继承**监听 socket 的 `O_NONBLOCK` / `O_ASYNC` 文件状态标志；要原子地设置，用 `accept4(..., SOCK_NONBLOCK | SOCK_CLOEXEC)`。

> **记忆点：** `accept` 只是从队列“领人”，返回的 `conn_fd` 才是这条连接；队列空时阻塞，非阻塞时返回 `EAGAIN`，新 fd 不继承监听 fd 的非阻塞标志。

#### `connect`：主动发起连接

```cpp
int connect(int sockfd, const struct sockaddr* addr, socklen_t addrlen);
```

**作用**：让客户端 socket 连接到服务端地址。对 `SOCK_STREAM`，这会触发 TCP 三次握手；对 `SOCK_DGRAM`，`connect` 不会发报文，只是记录默认对端，之后的收发可以不带地址。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 客户端 socket fd，通常未 `bind` |
| `addr` | 服务端地址（`sockaddr_in`），`sin_port` 是服务端监听端口 |
| `addrlen` | 地址结构字节数 |

客户端一般不 `bind`：内核在 `connect` 时自动分配一个临时本地端口（ephemeral port），范围见 `/proc/sys/net/ipv4/ip_local_port_range`。要指定源端口或源 IP 时才先 `bind`。

**阻塞行为**：阻塞 fd 上 `connect` 会等到握手成功或失败；非阻塞 fd 上可能返回 `-1` / `EINPROGRESS`，之后通过 `select`/`poll` 可写事件 + `getsockopt(SO_ERROR)` 判断结果（后续任务）。

**返回值**

- 成功 `0`；
- 失败 `-1`，常见 `ECONNREFUSED`（目标端口没有进程监听）、`ETIMEDOUT`（握手超时）、`ENETUNREACH`（网络不可达）、`EHOSTUNREACH`（主机不可达）、`EISCONN`（已经连接过）、`EINTR`、`EINPROGRESS` / `EALREADY`（非阻塞）。

TCP 连接失败后 socket 状态不保证可复用，可移植的写法是 `close` 后重新 `socket`。

> **记忆点：** `connect` 由内核挑临时源端口并发起握手，不需要客户端 `bind`；无人监听是 `ECONNREFUSED`，无响应是 `ETIMEDOUT`，阻塞调用要等握手结束才返回。

#### `getpeername`：查询对端地址

```cpp
int getpeername(int sockfd, struct sockaddr* addr, socklen_t* addrlen);
```

**作用**：查询一个**已连接** socket 的对端地址。本任务在 `accept` 之后调用它，拿到客户端 `IP:port` 用于日志。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 已连接 socket，即 `conn_fd` |
| `addr` | 输出缓冲区，实际指向 `sockaddr_in` |
| `addrlen` | 值-结果参数；调用前写缓冲区大小，返回后是实际大小 |

和 `accept` 一样，缓冲区太小会截断地址，并把 `addrlen` 改成实际所需大小。

**返回值**：成功 `0`；失败 `-1`，常见 `ENOTCONN`（socket 未连接）、`EBADF`、`EFAULT`、`EINVAL`、`ENOTSOCK`。

拿到的是网络字节序地址，需要：

```cpp
char ip[INET_ADDRSTRLEN];
inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));   // 二进制 IP → 字符串
uint16_t port = ntohs(peer.sin_port);                // 端口转回主机序
```

> **记忆点：** `getpeername` 只能查已连接 socket，失败常见 `ENOTCONN`；`addrlen` 是值-结果参数，`inet_ntop` 只转 IP，端口要单独 `ntohs`。

#### `recv`：接收数据

```cpp
#include <sys/socket.h>
ssize_t recv(int sockfd, void* buf, size_t len, int flags);
```

**作用**：从 socket 接收数据。`recv(fd, buf, len, 0)` 基本等价于 `read(fd, buf, len)`，区别是多了一个 `flags` 参数；内核实现上 `recv` 通常等价于 `recvfrom(fd, buf, len, flags, NULL, NULL)`，所以 `strace` 里看到的是 `recvfrom`。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 已连接 fd（服务端是 `conn_fd`） |
| `buf` | 接收缓冲区，必须有至少 `len` 字节可写空间 |
| `len` | 本次最多接收的字节数，通常传 `sizeof(buf)` |
| `flags` | 通常 `0`；常用还有 `MSG_DONTWAIT`（本次调用非阻塞）、`MSG_PEEK`（看一眼不消费）、`MSG_WAITALL`（尽量等满 `len`） |

**返回值**

| 返回值 | 含义 |
|---|---|
| `> 0` | 实际收到的字节数，可能小于 `len` |
| `0` | 对端执行了有序关闭（发送 FIN）；也可能是长度 0 的接收请求或 0 长度数据报 |
| `-1` | 出错，看 `errno`：`EAGAIN`/`EWOULDBLOCK`（非阻塞且无数据）、`EINTR`（被信号打断）、`ECONNREFUSED`、`ENOTCONN`、`EBADF`、`EFAULT` 等 |

几个关键行为：

- 阻塞 fd 上没数据时，`recv` 会睡到有数据或对端关闭；
- `recv` 一旦有数据就返回“当前可用”的部分，**不会**为了凑满 `len` 而等待（除非 `MSG_WAITALL`，但被信号打断或对端关闭时仍可能少于 `len`）；
- TCP 是字节流，`recv` 的返回值没有消息边界含义，一次可能读到半条消息，也可能读到多条消息（任务 5 的粘包/拆包）；
- 对数据报 socket，若数据报大于 `buf`，多出的部分可能被丢弃。

> **记忆点：** `recv` 返回 `0` 才是对端有序关闭，返回正数只代表“这次读到了这么多字节”，既不保证读满 `len`，也不对应一条完整消息。

#### `send`：发送数据

```cpp
ssize_t send(int sockfd, const void* buf, size_t len, int flags);
```

**作用**：向已连接 socket 发送数据。`send(fd, buf, len, 0)` 基本等价于 `write(fd, buf, len)`，区别是多一个 `flags`；内核实现上通常等价于 `sendto(fd, buf, len, flags, NULL, 0)`，所以 `strace` 里看到的是 `sendto`。

**参数**

| 参数 | 含义 |
|---|---|
| `sockfd` | 已连接 fd |
| `buf` | 要发送的数据，只读 |
| `len` | 请求发送的字节数 |
| `flags` | 通常 `0`；本任务用 `MSG_NOSIGNAL` |

常用 `flags`：

- `MSG_NOSIGNAL`：对端已关闭时不产生 `SIGPIPE`，`send` 仍返回 `-1` / `EPIPE`；
- `MSG_DONTWAIT`：本次调用非阻塞；
- `MSG_MORE`：告诉内核后面还有数据，可以攒一攒再发（类似 `TCP_CORK`）。

**返回值**

- 成功：实际写出的字节数，**可能小于 `len`**；发送缓冲区满时，阻塞 fd 会阻塞到有空间，非阻塞 fd 返回 `-1` / `EAGAIN`；
- 失败：`-1`，常见 `EPIPE`（连接已被关闭；未设 `MSG_NOSIGNAL` 时还会收到 `SIGPIPE` 终止进程）、`ECONNRESET`（对端复位）、`EMSGSIZE`（消息过大，无法原子发送）、`EINTR`、`ENOTCONN`、`EBADF`、`ENOTSOCK`。

**注意**：`send` 返回成功只表示数据已放入内核发送缓冲区，不代表对端已经收到；要保证 `len` 字节都写出去，必须比较累计发送字节数：

```cpp
std::size_t off = 0;
while (off < len) {
    ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EINTR) continue;
        perror("send");
        return false;
    }
    off += static_cast<std::size_t>(n);
}
```

对 TCP 且 `len > 0` 时，`send` 正常不会返回 0；循环里仍可加 `n == 0` 的防御，避免极端情况下死循环。

> **记忆点：** `send` 返回值小于 `len` 是“部分写”而不是失败；成功只代表进了内核缓冲区，必须循环到全部发出，`MSG_NOSIGNAL` 用来把对端关闭变成 `EPIPE` 而不是 `SIGPIPE`。

#### `close`：关闭 fd

```cpp
#include <unistd.h>
int close(int fd);
```

**作用**：关闭文件描述符，释放本进程对底层“打开文件描述”的一层引用。对 socket 来说：

- 若这是最后一个引用，内核开始拆除连接，默认会尽量把已排队的数据发完（优雅关闭）；
- 关闭后该 fd 数值可以立即被后续 `socket`/`accept`/`open` 复用；
- 对 `conn_fd` 关闭只影响这一条连接，`listen_fd` 不受影响。

**参数**：`fd`，要关闭的描述符。

**返回值**：成功 `0`；失败 `-1`，常见 `EBADF`（fd 无效）、`EINTR`、`EIO`。

**注意**：

- `close` 返回 `EINTR` 时**不要重试**：Linux 上 fd 可能已经被关闭，重试有概率关掉一个已被复用给其他对象的新 fd；
- 可以在 `close` 时检查错误，但只用于诊断，不要盲目重试；
- 每条 `conn_fd` 的每条退出路径都要 `close`，否则会 fd 泄漏；`listen_fd` 在服务退出时关闭。

> **记忆点：** `close` 关闭的是“本进程的引用”，最后一个引用关闭才开始拆 TCP 连接；`EINTR` 不能重试，fd 可能已被回收复用。

#### 本任务调用关系速记

```text
socket ──► setsockopt(SO_REUSEADDR) ──► bind ──► listen
                                                    │
                                                    ▼
                                          accept ──► conn_fd
                                                    │
                                     getpeername ◄──┤
                                                    ▼
                                        recv ──► send（循环）
                                                    │
                                          recv == 0 / 错误
                                                    ▼
                                                 close
```

> **记忆点：** 服务端三步创建连接：`bind` 占地址、`listen` 开张、`accept` 领一条新 fd；之后 `recv` 读、`send` 循环写、`close` 收尾，`listen_fd` 全程只负责接客。

## 2. 任务 1.2：阻塞式 TCP echo server

### 2.1 调用顺序

```text
socket(AF_INET, SOCK_STREAM, 0)
  → setsockopt(SO_REUSEADDR)
  → bind(0.0.0.0:9000)
  → listen(SOMAXCONN)
  → while (true):
        accept()                         // 没有连接就阻塞
        getpeername() + inet_ntop()      // 打印对端 ip:port
        while (true):
            recv(conn_fd)                // 没有数据就阻塞
            > 0 → send_all() 原样回显
            == 0 / < 0 → break
        close(conn_fd)
```

### 2.2 实现要点

**地址与端口**

```cpp
sockaddr_in addr{};
addr.sin_family = AF_INET;
addr.sin_addr.s_addr = htonl(INADDR_ANY);                 // 0.0.0.0，所有网卡
addr.sin_port = htons(static_cast<uint16_t>(port));       // 端口必须网络字节序
```

端口默认 `9000`，`argv[1]` 可覆盖；用 `strtol` 而非 `std::stoi`，避免非法输入抛异常，并检查范围 `1..65535`。

> **记忆点：** 地址和端口字段一律过 `htonl`/`htons`，`INADDR_ANY` 虽然值为 0 也照写；解析端口用 `strtol` 能同时验证非法字符和溢出。

**`SO_REUSEADDR`**

必须在 `bind` 之前设置：

```cpp
int yes = 1;
setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
```

它解决的是“端口处于 `TIME_WAIT` 时能否立即重新绑定”，不是让两个进程同时监听同一端口（那是 `SO_REUSEPORT`）。实测杀掉服务器后立即重启同一端口，没有 `EADDRINUSE`。

> **记忆点：** `SO_REUSEADDR` 要在 `bind` 前设，解决的是 `TIME_WAIT` 期间重新绑定，不是多进程共占端口。

**打印对端地址**

`accept` 后调用 `getpeername`，再用 `inet_ntop` 把二进制地址转成字符串：

```cpp
sockaddr_in peer{};
socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
getpeername(conn_fd, reinterpret_cast<sockaddr*>(&peer), &peer_len);
inet_ntop(AF_INET, &peer.sin_addr, ip, static_cast<socklen_t>(sizeof(ip)));
ntohs(peer.sin_port);   // 端口从网络序转回主机序
```

实测日志：

```text
client connected: 127.0.0.1:60490
```

> **记忆点：** `inet_ntop` 只转 IP，端口要单独 `ntohs`；`socklen_t` 与 `size_t` 之间用 `static_cast` 显式转换。

**部分写：`send_all`**

`send` 返回值可能小于请求长度，必须循环：

```cpp
std::size_t off = 0;
while (off < len) {
    ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EINTR) continue;
        perror("send");
        return false;
    }
    off += static_cast<std::size_t>(n);
}
```

`MSG_NOSIGNAL` 让“对端已关闭”时 `send` 返回 `-1`/`EPIPE`，而不是触发 `SIGPIPE` 直接杀进程（任务 4.2 会专门复现）。

> **记忆点：** `send` 返回值小于 `len` 只代表发出去一部分，不是失败；写网络数据必须循环到全部发完。

**读循环与关闭**

```cpp
ssize_t n = recv(conn_fd, buf, sizeof(buf), 0);
if (n < 0) { if (errno == EINTR) continue; perror("recv"); break; }
if (n == 0) break;                                     // 对端关闭
send_all(conn_fd, buf, static_cast<std::size_t>(n));   // 回显
...
close(conn_fd);                                        // 每条连接必须关
```

`accept` 失败时区分 `EINTR` 重试，其他错误（如 `EMFILE`）打印后 `continue`，不让单个连接失败拖垮整个服务。

> **记忆点：** 每条 `conn_fd` 在 `recv == 0` 或出错后都要 `close`，否则 fd 会随连接数线性泄漏，最后 `accept` 返回 `EMFILE`。

### 2.3 编译

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror \
    -g -O0 tcp_blocking_server.cpp -o /tmp/d13_blocking_server
```

实测零警告，构建成功。

> **记忆点：** 判断系统调用失败统一用 `< 0`，不要用 `!= 0`——`accept` 成功返回的 fd 合法值可能是 `0`。

### 2.4 `strace` 实测调用链

```bash
strace -f -e trace=network -s 200 /tmp/d13_blocking_server 19003
```

客户端发送 `hello-strace` 后的完整网络调用：

```text
socket(AF_INET, SOCK_STREAM, IPPROTO_IP) = 3
setsockopt(3, SOL_SOCKET, SO_REUSEADDR, [1], 4) = 0
bind(3, {sa_family=AF_INET, sin_port=htons(19003), sin_addr=inet_addr("0.0.0.0")}, 16) = 0
listen(3, 4096) = 0
accept(3, NULL, NULL) = 4
getpeername(4, {sa_family=AF_INET, sin_port=htons(60490), sin_addr=inet_addr("127.0.0.1")}, [16]) = 0
recvfrom(4, "hello-strace", 4096, 0, NULL, NULL) = 12
sendto(4, "hello-strace", 12, MSG_NOSIGNAL, NULL, 0) = 12
recvfrom(4, "", 4096, 0, NULL, NULL) = 0
accept(3, NULL, NULL) = ? ERESTARTSYS (To be restarted if SA_RESTART is set)
```

观察结论：

- `listen_fd = 3`、`conn_fd = 4`，与 1.4 的结论一致；
- `recv`/`send` 在 glibc 中分别落到 `recvfrom`/`sendto`；
- `recvfrom(...) = 0` 表示客户端关闭，随后服务端 `close(4)` 回到 `accept`；
- 第二次 `accept` 阻塞，收到 `SIGTERM` 后显示 `ERESTARTSYS`，说明它确实停在 `accept` 上。

> **记忆点：** `recv` 返回 0 不是“读到空数据”，而是对端关闭；此时必须 `close(conn_fd)` 再回到 `accept`。

### 2.5 单连接阻塞模型实测

**大消息与部分读写**：客户端一次发送 10006 字节，服务端 buf 只有 4096，靠 `recv`/`send` 循环完整回显：

```text
sent: 10006 echoed: 10006 match: True
```

**两个客户端**：c1 保持连接时，c2 能完成 TCP 握手（连接进入 backlog 队列），但收不到回显；c1 关闭后 c2 立即被服务并被回显：

```text
c1 echo: b'A'
c2 在 c1 打开期间收不到回显 -> 单连接阻塞模型符合预期
c1 关闭后 c2 echo: b'B'
```

**监听状态**：

```text
LISTEN 0 4096 0.0.0.0:19000 0.0.0.0:* users:(("d13_blocking_se",pid=11550,fd=3))
```

> **记忆点：** 阻塞模型下第二个客户端的握手能成功（内核代劳），但服务必须等第一个连接 `close` 后才会 `accept` 它；服务端此时卡在 `recv(conn_fd)` 或 `accept(listen_fd)`。

### 2.6 易错点

1. 只包含 `<sys/socket.h>` 不够：`sockaddr_in`、`INADDR_ANY`、`htons` 需要 `<netinet/in.h>`，`inet_ntop` 需要 `<arpa/inet.h>`，`close` 需要 `<unistd.h>`。
2. `main` 的第二个参数必须是 `char* argv[]`，写成 `int argv[]` 编译不过。
3. `accept` 返回 fd，不能用 `!= 0` 判断失败；所有系统调用统一用 `< 0`。
4. `recv` 的返回值不能丢：不区分 `0`/`-1` 就不会关闭连接，不检查 `> 0` 的长度就会回显错误字节数。
5. 每条连接都要 `close(conn_fd)`；只 `accept` 不 `close` 会 fd 泄漏。
6. `bind` 的地址参数用 `reinterpret_cast<const sockaddr*>(&addr)`，不要 C 风格强转丢 `const`。
7. `send` 不能假设一次发完；阻塞 fd 上也可能部分写。
8. 端口与 `socklen_t`/`ssize_t`/`size_t` 的转换要写 `static_cast`，不要靠关警告。

> **记忆点：** 网络代码最常见的两类坑是“忘了 `close` 连接 fd”和“把 `send` 当成一定全发出去”；编译能过不代表连接生命周期正确。

## 3. 任务 1.3：TCP 客户端

### 3.1 参数与调用流程

```text
./tcp_client host port [message]
```

| 参数 | 内容 | 例 |
|---|---|---|
| `argv[0]` | 程序名 / 启动路径 | `/tmp/d13_client` |
| `argv[1]` | `host`，IPv4 点分十进制 | `127.0.0.1` |
| `argv[2]` | `port`，1..65535 | `9000` |
| `argv[3]` | 可选 message，默认 `hello` | `889999` |

`argc` 把程序名也算进去，所以用户参数从 `argv[1]` 开始，标准保证 `argv[argc] == nullptr`。

调用流程：

```text
socket → inet_pton(host) + htons(port) → connect → send_all
      → recv 直到收满 message.size() → 打印回显 → close
```

> **记忆点：** `argc` 包含程序名，用户参数从 `argv[1]` 开始；`argv[0]` 只代表程序自己。

### 3.2 关键实现

**目标地址与端口**

```cpp
sockaddr_in addr{};
addr.sin_family = AF_INET;
addr.sin_port = htons(static_cast<uint16_t>(port));
if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { /* 格式错或系统错 */ }
```

`inet_pton` 返回值：`1` 成功、`0` 格式不合法、`-1` 系统错误。客户端不能填 `INADDR_ANY`（那是 `bind` 的本地监听语义），必须填服务端 IP；`sin_port` 必须 `htons`。

> **记忆点：** 客户端地址 = 服务端 IP + `htons(port)`；`INADDR_ANY` 只属于服务端的 `bind`。

**connect 错误解释**

```cpp
if (connect(sockfd, reinterpret_cast<const sockaddr*>(&addr),
            static_cast<socklen_t>(sizeof(addr))) < 0) {
    const int err = errno;   // 先保存，perror 可能改 errno
    perror("connect");
    explain_connect_error(err);
    close(sockfd);
    return 1;
}
```

实测：

```text
$ ./tcp_client 127.0.0.1 9099
connect: Connection refused
  ECONNREFUSED: 目标地址和端口上没有进程监听
```

常见错误码：

| errno | 含义 |
|---|---|
| `ECONNREFUSED` | 目标端口没有进程监听（对方回了 RST） |
| `ETIMEDOUT` | 握手超时，可能被防火墙丢弃或网络不通 |
| `ENETUNREACH` | 网络不可达，检查路由 |
| `EHOSTUNREACH` | 主机不可达 |

> **记忆点：** `connect` 只有 `0` 和 `-1`；先保存 `errno` 再解释，`ECONNREFUSED` 是“端口没人监听”，不是“网络不通”。

**发送：`send_all`**

复用服务端的循环写法处理部分写，`MSG_NOSIGNAL` 避免对端关闭时触发 `SIGPIPE`。发送长度用 `message.size()`，不是 `sizeof(buf)`。

> **记忆点：** 发送字符串用 `std::string::size()` / `strlen`，`sizeof(数组)` 是容量不是内容长度。

**接收：收满已知长度就停**

```cpp
while (echoed.size() < message.size()) {
    const std::size_t want = std::min(sizeof(buf), message.size() - echoed.size());
    const ssize_t n = recv(sockfd, buf, want, 0);
    if (n < 0) { /* EINTR 重试，其他错误关闭 */ }
    if (n == 0) { /* 对端提前关闭 */ }
    echoed.append(buf, static_cast<std::size_t>(n));
}
```

不能写成“一直 `recv` 到返回 0”：echo server 要等客户端关闭才会关闭连接，客户端先等 0 会双方僵死。请求长度用剩余未收字节数，避免多读。

> **记忆点：** 已知要收多少字节时，收满就停；`recv` 读到 0 只适用于“对端会主动关闭”的协议。

### 3.3 编译与实测

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Werror \
    -g -O0 tcp_client.cpp -o /tmp/d13_client
```

零警告。实测正常路径：

```text
$ ./tcp_client 127.0.0.1 9000
sent: 5 bytes
echo: hello

$ ./tcp_client 127.0.0.1 9000 'hello, d13'
sent: 10 bytes
echo: hello, d13

$ ./tcp_client 127.0.0.1 9000 <10000 字节>
sent: 10000 bytes
echo: <10000 字节原样返回>
```

错误路径：

```text
$ ./tcp_client
usage: ./tcp_client host port [message]
...
$ ./tcp_client 127.0.0.1 70000
invalid port: 70000 (expect 1-65535)
$ ./tcp_client not-an-ip 9000
invalid IPv4 address: not-an-ip
```

服务端日志：

```text
client connected: 127.0.0.1:56016
client closed: 127.0.0.1:56016
```

没有再出现“客户端发完不读就关闭”导致的 `recv: Connection reset by peer`。

> **记忆点：** 客户端 `send` 后必须把回显读走再 `close`；带着未读数据关闭会发 RST，服务端看到 `ECONNRESET`。

## 4. 任务 1.4：观测与实验

### 4.1 `ss` 观察 LISTEN 与 ESTAB

服务器监听、客户端连上但没发数据时：

```text
$ ss -ltnp | grep 9001
LISTEN 0 4096 0.0.0.0:9001 0.0.0.0:* users:(("d13_blocking_se",pid=30337,fd=3))

$ ss -tnp | grep 9001
ESTAB 0 0 127.0.0.1:51072 127.0.0.1:9001 users:(("python3",pid=30367,fd=3))
ESTAB 0 0 127.0.0.1:9001 127.0.0.1:51072 users:(("d13_blocking_se",pid=30337,fd=4))
```

- `LISTEN` 一条，fd=3，是 `listen_fd`；
- `ESTAB` 两条是同一个连接的两端：客户端临时端口 51072，服务端端口 9001；服务端这行 fd=4，正是 `accept` 返回的 `conn_fd`。

> **记忆点：** `ss -ltnp` 看监听，`ss -tnp` 看已建立连接；同一连接会出现两行，服务端行的 fd 就是 `conn_fd`。

### 4.2 客户端连上不发数据，服务端卡在哪

实验：客户端只 `connect` 不 `send`，保持连接，查看服务端 `/proc/<pid>/wchan` 和 fd。

```text
# 客户端连接后不发数据
$ cat /proc/30337/wchan
wait_woken
$ ls /proc/30337/fd
0 1 2 3 4        # 3=listen_fd, 4=conn_fd

# 客户端关闭后
$ cat /proc/30337/wchan
inet_csk_accept
$ ls /proc/30337/fd | wc -l
4                # 只剩 0,1,2,3
```

- `wait_woken`：进程睡在等待数据上，对应 `recv(conn_fd)`；
- `inet_csk_accept`：连接处理完，进程回到 `accept(listen_fd)` 等下一个；
- fd 数从 5 回到 4，说明 `conn_fd` 已经 `close`。

> **记忆点：** `wchan=wait_woken` 说明卡在 `recv`，`wchan=inet_csk_accept` 说明卡在 `accept`；fd 数量回落说明连接已关闭。

### 4.3 第二个客户端的处理顺序

见 2.5 单连接阻塞模型实测：第二个客户端的三次握手由内核完成，连接进入 backlog 队列，但进程在第一个连接 `close` 前不会 `accept` 它。

> **记忆点：** 握手成功不等于被服务；阻塞单线程模型里，第二个连接只是在队列里排队。

### 4.4 客户端关闭后 `recv` 返回什么

- 客户端正常 `close`（或 Ctrl+C 导致进程退出、fd 被关闭）→ 服务端 `recv` 返回 `0`，日志打印 `client closed`；
- 若客户端关闭时接收缓冲区还有未读数据 → 内核发 RST，服务端 `recv` 返回 `-1` / `ECONNRESET`。

两种现象实测都出现过：先收完回显再关闭的客户端让服务端打印 `client closed`；早期“发完就退出”的客户端让服务端打印 `recv: Connection reset by peer`。

> **记忆点：** 对端正常关闭看 `recv == 0`；`ECONNRESET` 通常是对方带着未读数据关闭或异常终止。

### 4.5 strace 调用链

见 2.4 `strace` 实测调用链。核心顺序：

```text
socket → setsockopt(SO_REUSEADDR) → bind → listen
       → accept(返回 conn_fd) → getpeername
       → recvfrom → sendto → recvfrom(0) → accept
```

> **记忆点：** 一次完整 echo 在 `strace` 里就是 `accept` 出 conn_fd、`recvfrom`/`sendto` 往返、`recvfrom=0` 关闭、再回到 `accept`。
