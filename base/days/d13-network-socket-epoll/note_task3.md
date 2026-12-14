# D13 任务 3：非阻塞 IO 与 epoll

> 环境：WSL2 Ubuntu 24.04，g++ 13.3.0。
> 代码目录：[code/](code/)，源码 [nonblocking_demo.cpp](code/nonblocking_demo.cpp)、[select_echo_server.cpp](code/select_echo_server.cpp)、[epoll_basic.cpp](code/epoll_basic.cpp)、[epoll_lt_et.cpp](code/epoll_lt_et.cpp)。
> 本笔记覆盖任务 3.1（非阻塞 fd）、3.2（select/poll/epoll 对比）、3.3（epoll 骨架）、3.4（LT/ET）；标“实测”的内容均来自本机编译和运行。

## 0. 速查

- 非阻塞 `recv` / `accept` 没数据时返回 `-1` / `EAGAIN`；`0` 仍然表示对端关闭。
- `select`：`fd_set` 位图，内核每次扫描全部 fd，受 `FD_SETSIZE`（通常 1024）限制。
- `poll`：`pollfd` 数组，无 1024 限制，但仍要每次扫描和复制整个数组。
- `epoll`：`epoll_ctl` 注册一次，内核维护兴趣列表/就绪列表，`epoll_wait` 只返回就绪 fd。
- LT：没处理完就继续通知；ET：只通知状态变化，必须循环读到 `EAGAIN`。
- ET 的前提：fd 非阻塞 + `EPOLLET` + 读/accept 都循环到 `EAGAIN`。

> **记忆点：** `select`/`poll` 是“每次把名单交给内核逐个查”，`epoll` 是“登记一次，内核有动静再通知”；LT 是“没处理完继续提醒”，ET 是“只提醒变化”。

## 1. 导入：为什么需要 IO 多路复用

单线程阻塞模型的问题：线程卡在 `recv(conn_fd)` 上时，无法同时等待其他连接；一个连接一个线程虽然能解决，但连接数一多，线程栈和调度成本都很高。

非阻塞轮询的问题：把 fd 设成非阻塞后，可以循环问“你有数据吗”，但没人有数据时 CPU 会空转，而且 fd 越多，空转越浪费。

IO 多路复用解决的正是这个问题：**让一个线程同时等待多个 fd，没事件时睡眠，有事件时被内核唤醒**。三种机制：

| 机制 | 一句话 |
|---|---|
| `select` | 把 fd 集合交给内核，内核逐个检查，返回后自己再遍历找出就绪项 |
| `poll` | 用数组代替位图，去掉了 1024 限制，但仍然是逐个检查 |
| `epoll` | 把 fd 注册到内核，内核用回调/就绪队列维护，直接返回就绪项 |

类比：

- `select`：每次把名单交给前台，前台逐个查，查完名单还被画花了，下次要重写；
- `poll`：名单换成表格，不用重画，但前台还是逐个查；
- `epoll`：前台建了登记簿，谁有动静就往“就绪盒子”里丢一张条，你每次只看盒子。

> **记忆点：** 多路复用的本质是“用一个线程睡在多个 fd 上”；`select`/`poll` 的成本在“每次全量扫描”，`epoll` 的成本在“注册一次，之后只看就绪列表”。

## 2. select / poll / epoll 分别是什么

### 2.1 `select`

```cpp
#include <sys/select.h>
int select(int nfds, fd_set* readfds, fd_set* writefds,
           fd_set* exceptfds, struct timeval* timeout);
```

- `readfds` / `writefds` / `exceptfds` 是三个 `fd_set` 位图，分别表示关心“可读 / 可写 / 异常”的 fd；
- `nfds` 必须是**最大 fd + 1**，内核只扫描 `0..nfds-1`；
- 用 `FD_ZERO`、`FD_SET`、`FD_ISSET` 操作集合；
- `timeout` 是超时时间，传 `NULL` 表示永久等待；
- 返回就绪 fd 的总数，`0` 表示超时，`-1` 表示错误。

关键缺点：

1. **fd 上限**：`fd_set` 用固定大小的位图，`FD_SETSIZE` 通常是 1024，fd 超过这个范围行为未定义；
2. **每次全量扫描**：内核和用户态都要遍历整个集合，复杂度 O(n)；
3. **集合被原地改写**：返回后 `fd_set` 里只剩就绪的 fd，下一轮必须重新 `FD_ZERO` / `FD_SET` 重建；
4. **每次调用都要把集合从用户态复制到内核态**。

实测思路：`select` 适合“fd 很少、且需要跨平台”的场景，不适合上万连接。

> **记忆点：** `select` 的三件麻烦事：1024 限制、每次重建集合、每次全量扫描；它返回的是“就绪总数 + 被改写的位图”，不是就绪 fd 列表。

#### select 实测：单线程 echo server

`code/select_echo_server.cpp` 用 `select` 同时管理 listen fd 和多个客户端连接：

- 每轮循环先 `FD_ZERO` 再重建 `read_set` / `write_set`，不能复用上一轮被改写的结果；
- `nfds = max_fd + 1`；`accept4` 拿到的 fd 若 `>= FD_SETSIZE` 直接关闭，避免 `FD_SET` 越界；
- listen fd 和连接 fd 都是非阻塞：`accept` 循环到 `EAGAIN`；`send` 遇到 `EAGAIN` 时把剩余数据留在 `out` 缓冲，下一轮再注册写集合。

实测（本机）：3 个客户端并发回显正常；单连接发送 100000 字节全部原样返回；日志显示每次 `recv` 读出 4096 字节，对端关闭时 `recv` 返回 0。

另一个实测细节：`printf 'hello\n' | nc 127.0.0.1 9000` 会一直挂着（3 秒后被 `timeout` 杀掉），因为 nc 发送完不关闭写端；加 `-N` 让 nc 在 stdin EOF 后关闭 socket，服务端才能收到 EOF 并关闭连接。

> **记忆点：** `select` 示例的必备动作：每轮重建集合、`nfds = max_fd + 1`、`fd >= FD_SETSIZE` 拒绝、非阻塞下 `accept`/`recv` 循环到 `EAGAIN`；没发完的数据留缓冲，下一轮放进写集合。测试用 `nc -N`，否则 nc 不关闭写端，服务端等不到 EOF。

### 2.2 `poll`

```cpp
#include <poll.h>
int poll(struct pollfd* fds, nfds_t nfds, int timeout);
```

```cpp
struct pollfd {
    int   fd;       // 负数表示忽略这一项
    short events;   // 输入：关心的事件，如 POLLIN
    short revents;  // 输出：实际发生的事件
};
```

- 用数组代替 `fd_set`，没有 `FD_SETSIZE` 的 1024 限制（上限由内存和 `ulimit -n` 决定）；
- `events` 是输入，`revents` 是输出，**不需要重建整个集合**；
- `fd` 传负数时这一项被忽略，方便动态增删；
- `POLLERR`、`POLLHUP`、`POLLNVAL` 即使没在 `events` 里请求，也可能出现在 `revents` 中；
- 返回就绪项个数，`0` 超时，`-1` 错误。

关键缺点：和 `select` 一样，每次调用仍要**复制整个数组**并**逐个扫描**，复杂度 O(n)。fd 很多但活跃很少时，大部分工作都是无效的。

> **记忆点：** `poll` 解决了 `select` 的 1024 限制和“集合被改写”问题，但没解决“每次全量扫描 + 全量复制”，所以连接数很大时仍然慢。

### 2.3 `epoll`

`epoll` 是 Linux 专有接口，拆成三个系统调用：

```cpp
#include <sys/epoll.h>

int epoll_create1(int flags);                       // 创建 epoll 实例，flags 常用 EPOLL_CLOEXEC
int epoll_ctl(int epfd, int op, int fd,
              struct epoll_event* event);           // op: ADD / MOD / DEL
int epoll_wait(int epfd, struct epoll_event* events,
               int maxevents, int timeout);         // 返回就绪事件个数
```

`epoll_event`：

```cpp
struct epoll_event {
    uint32_t events;    // EPOLLIN / EPOLLOUT / EPOLLRDHUP / EPOLLET ...
    epoll_data_t data;  // union：可以是 fd，也可以是指针
};
```

核心结构：

- **兴趣列表**：`epoll_ctl(ADD/MOD/DEL)` 把 fd 注册进去，只注册一次；
- **就绪列表**：内核在 fd 状态变化时把它挂到就绪列表；
- `epoll_wait` 只把就绪列表里的项复制到用户数组，**不扫描未就绪的 fd**，复杂度 O(就绪数)。

常用事件位：

| 事件 | 含义 |
|---|---|
| `EPOLLIN` | 可读 |
| `EPOLLOUT` | 可写（发送缓冲区有空间） |
| `EPOLLRDHUP` | 对端关闭写方向（半关闭） |
| `EPOLLHUP` | 挂断 |
| `EPOLLERR` | 错误 |
| `EPOLLET` | 边缘触发模式（默认是水平触发） |

注意：

- `EPOLLERR` / `EPOLLHUP` 即使没注册也可能被报告，必须处理；
- `data` 是 union：可以存 `fd`，也可以存 `struct Connection*` 指针（任务 6 用 `data.ptr`）；
- `epoll` 不支持普通文件和目录：`epoll_ctl(ADD)` 会返回 `EPERM`；
- 关闭 fd 前建议显式 `EPOLL_CTL_DEL`，不要依赖 close 自动移除的隐式行为。

> **记忆点：** `epoll` 只注册一次、只返回就绪项，所以 fd 越多优势越明显；但它不是“零成本”，每次 `epoll_ctl` 和事件回调仍有开销，而且只支持 Linux。

### 2.4 三者对比

| 机制 | 能否突破 1024 fd | 每次调用是否复制整个集合 | 返回后如何找就绪 fd | 时间复杂度 | 适用场景 |
|---|---|---|---|---|---|
| `select` | 否（`FD_SETSIZE`） | 是 | 遍历 `fd_set` | O(n) | 少量 fd、跨平台 |
| `poll` | 是 | 是 | 遍历 `pollfd` 数组 | O(n) | 中等数量、语义简单 |
| `epoll` | 是 | 否（内核维护兴趣列表） | 直接读就绪数组 | O(就绪数) | 大量连接、Linux |

补充：

- `select` / `poll` 的 O(n) 是“每次调用都扫描全部 fd”，即使只有 1 个活跃；
- `epoll` 的 O(1) 是“注册/修改单个 fd”的均摊成本，`epoll_wait` 只和就绪数相关；
- “能否突破 1024”不是 `poll`/`epoll` 的错，进程还有 `ulimit -n` 的上限；
- LT/ET 是 epoll 特有的触发模式，`select`/`poll` 只有水平触发语义。

> **记忆点：** 选型口诀：fd 少且要跨平台用 `select`；fd 中等、想要简单用 `poll`；Linux 上大量连接用 `epoll`。

## 3. 任务 3.1：非阻塞 fd

### 3.1 设置非阻塞

```cpp
int flags = fcntl(fd, F_GETFL, 0);
fcntl(fd, F_SETFL, flags | O_NONBLOCK);
```

另一种原子方式是在 `accept4` 时直接带标志：

```cpp
int conn_fd = accept4(listen_fd, ..., SOCK_NONBLOCK | SOCK_CLOEXEC);
```

`socket` 的 `type` 参数也支持 `SOCK_NONBLOCK`（Linux 2.6.27+）。

几个要点：

- `O_NONBLOCK` 是**打开文件描述**的属性，`dup` 出来的 fd 共享同一个描述，会一起变成非阻塞；
- `MSG_DONTWAIT` 是**单次调用**的非阻塞开关，不影响 fd 本身；
- Linux 上 `accept` 返回的新 fd **不继承** `listen_fd` 的 `O_NONBLOCK`，需要单独设置，或者用 `accept4` 的 `SOCK_NONBLOCK`。

> **记忆点：** `O_NONBLOCK` 改的是“打开文件描述”，影响所有引用它的 fd；`MSG_DONTWAIT` 只影响这一次调用；新 accept 的 fd 不会自动继承非阻塞。

### 3.2 返回值判定

| 返回值 | 含义 | 处理 |
|---|---|---|
| `> 0` | 读到了字节 | 继续处理 |
| `0` | 对端有序关闭（TCP） | 关闭连接 |
| `-1` + `EAGAIN` / `EWOULDBLOCK` | 现在没数据，不是错误 | 等下一次事件 |
| `-1` + `EINTR` | 被信号打断 | 重试 |
| `-1` + 其他 | 真错误 | 打印 `errno` 并关闭 |

阻塞 fd 上不会返回 `EAGAIN`，而是直接睡在系统调用里。

> **记忆点：** 非阻塞代码必须把 `EAGAIN` 当“稍后再来”，把 `EINTR` 当“重试”，把 `0` 当“对端关闭”；只有其他 `-1` 才是真错误。

### 3.3 实测

`nonblocking_demo.cpp` 在同一进程里模拟客户端，输出：

```text
listen_fd=3, port=35379
EAGAIN == EWOULDBLOCK: 1
accept on empty nonblocking listen_fd -> -1, errno=11 (Resource temporarily unavailable)
accepted conn_fd=5
recv on nonblocking conn_fd with no data -> -1, errno=11 (Resource temporarily unavailable)
recv after client sent -> 2 bytes: hi
recv after client close -> 0 (EOF / 对端关闭)
```

观察：

- `listen_fd=3`，客户端 fd=4，`accept` 返回 `conn_fd=5`；
- 空队列上非阻塞 `accept` 返回 `EAGAIN`；
- 没有数据时非阻塞 `recv` 返回 `EAGAIN`；
- 对端关闭后 `recv` 返回 `0`，和非阻塞无关；
- 本机 `EAGAIN == EWOULDBLOCK` 为真（Linux 上两者同值）。

> **记忆点：** 非阻塞只是把“等”变成“立刻返回 EAGAIN”，`0` 的语义不变；看到 `EAGAIN` 不要当错误关连接。

## 4. 任务 3.3：epoll 最小骨架

### 4.1 三件套

```cpp
int epfd = epoll_create1(EPOLL_CLOEXEC);

epoll_event ev{};
ev.events = EPOLLIN;
ev.data.fd = listen_fd;
epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev);

epoll_event events[64];
int n = epoll_wait(epfd, events, 64, -1);
```

- `epoll_create1` 创建 epoll 实例，返回 `epfd`；
- `epoll_ctl(ADD)` 把 fd 和关心的事件注册进去；
- `epoll_wait` 阻塞等待，返回就绪事件数组；`timeout = -1` 表示永久等待，`EINTR` 要 `continue`。

本任务的 `epoll_basic.cpp` 只做“监听 + accept + 打印地址 + 注册新 fd”；连接 fd 第一次可读时打印事件并关闭，避免 LT 模式下不读数据导致忙等。

> **记忆点：** epoll 的三步是 `create1` 建实例、`ctl` 注册 fd、`wait` 取就绪事件；`epoll_wait` 返回的是“就绪数组”，不是所有 fd。

### 4.2 事件位与 `data`

- `EPOLLIN`：有数据可读 / 有新连接；
- `EPOLLOUT`：发送缓冲区有空间；
- `EPOLLRDHUP`：对端关闭写方向；
- `EPOLLERR` / `EPOLLHUP`：错误/挂断，即使没注册也可能返回，必须处理；
- `EPOLLET`：边缘触发，不写就是水平触发。

`data` 是 union：

```cpp
ev.data.fd = conn_fd;       // 简单场景直接存 fd
// 或
ev.data.ptr = connection;   // 复杂场景存连接对象指针
```

`EPOLLOUT` 几乎总是就绪：如果长期注册它，`epoll_wait` 会一直立刻返回，形成忙等。正确做法是“有数据要写时用 `EPOLL_CTL_MOD` 打开，写完再关掉”。

> **记忆点：** `data` 是 union，存 fd 还是指针只能二选一；`EPOLLERR`/`EPOLLHUP` 必须处理，`EPOLLOUT` 不能长期注册。

### 4.3 实测

```text
epoll_basic listening on 0.0.0.0:9020, listen_fd=3, epfd=4
accepted conn_fd=5 from 127.0.0.1:45480
event on conn_fd=5 events=0x1 EPOLLIN (basic demo: close without reading)
```

观察：

- `listen_fd=3`、`epfd=4`、`conn_fd=5`，三个 fd 各自独立；
- 客户端发数据后，`epoll_wait` 返回 `conn_fd=5` 的 `EPOLLIN`；
- `events=0x1` 就是 `EPOLLIN` 的位值。

> **记忆点：** `epoll_wait` 只返回真正就绪的 fd；`data.fd` 让你不用遍历所有连接就能定位事件来源。

### 4.4 关闭顺序

推荐顺序：

```cpp
epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
close(fd);
```

- 不要依赖“close 自动从 epoll 移除”；
- `epoll_wait` 返回的一批事件里，前面的 fd 可能已经被关闭；如果关闭后 fd 号被新连接复用，后面的旧事件可能指向“同名不同人”的 fd；
- 任务 6 会用 `unordered_map` + `data.ptr` 检查连接是否还存在。

> **记忆点：** 先 `EPOLL_CTL_DEL` 再 `close`；事件批次里处理每个 fd 前都要确认它对应的连接还活着，不能假设一批事件都有效。

## 5. 任务 3.4：LT 与 ET

### 5.1 定义

- **LT（水平触发，Level Triggered）**：只要 fd 处于“可读/可写”状态，`epoll_wait` 就会一直通知；没处理完的数据下次还会提醒。
- **ET（边缘触发，Edge Triggered，`EPOLLET`）**：只在状态**变化**时通知一次，例如“从无数据变成有数据”“新连接到达”；如果一次没读完，剩余数据不会再次触发事件。

ET 的前提和正确写法：

1. fd 必须是非阻塞的，否则 `recv` 会把事件循环卡住；
2. 每次事件必须**循环 `recv` 直到 `EAGAIN`**，把当前可用的数据全部读走；
3. `accept` 也必须循环到 `EAGAIN`，否则同一批新连接会漏掉。

> **记忆点：** LT 是“没处理完继续提醒”，ET 是“只提醒状态变化”；ET 必须配合非阻塞 fd 和“读到 `EAGAIN`”的循环。

### 5.2 实验：1 MiB 数据，每次只读 1024 字节

实验程序 `epoll_lt_et.cpp` 有三种模式，客户端一次发送 1 MiB，服务端每个可读事件只 `recv` 1024 字节：

**LT 模式**

```text
lt event=1 recv=1024 total=1024
lt event=2 recv=1024 total=2048
lt event=3 recv=1024 total=3072
...
lt event=1025 recv=108 total=1048576
done: total=1048576 bytes, events=1025
conn_fd=5 closed, total=1048576
```

LT 会不断提醒“还有数据”，共 1025 个事件把 1 MiB 读完。注意有些 `recv` 只返回 970 字节：`recv` 本来就可能少于请求长度。

**ET 模式**

```text
et event=1 recv=1024 total=1024
et event=2 recv=1024 total=2048
et event=3 recv=1024 total=3072
（之后客户端保持连接 2.5 秒，没有新事件，total 停在 3072）
```

ET 只在前几次状态变化时通知；每次只读 1024 字节，剩余数据仍在内核缓冲区里，但**不会再触发事件**，连接“卡死”。

**ETFIX 模式（正确的 ET 写法）**

```text
etfix event=1 total=32741
etfix event=2 total=65482
etfix event=3 total=130964
etfix event=4 total=1048576
done: total=1048576 bytes, events=4
conn_fd=5 closed, total=1048576
```

每次事件用 `while (true) { recv; if EAGAIN break; }` 把可用数据全部读走，4 个事件就读完了 1 MiB。

> **记忆点：** ET 下“只读一次”不是少读一点，而是**永远读不到剩余数据**；实验里 LT 读了 1025 次共 1 MiB，ET 读了 3 次共 3072 字节就停了。

### 5.3 LT / ET 取舍

| | LT | ET |
|---|---|---|
| 通知条件 | 状态保持就通知 | 状态变化才通知 |
| 每次必须读完吗 | 不必，下次还会提醒 | 必须读到 `EAGAIN` |
| fd 非阻塞要求 | 不强制（但通常也用） | 必须 |
| 代码复杂度 | 低 | 高，容易漏读 |
| 事件次数 | 可能更多 | 更少 |
| 适合场景 | 简单服务器 | 高并发、希望减少唤醒 |

本任务先掌握 LT 的简单可靠；任务 6 的 echo server 建议先用 LT，确认正确后再考虑 ET。

> **记忆点：** 不确定时先用 LT；上 ET 前先问自己三件事：fd 非阻塞了吗、`recv` 读到 `EAGAIN` 了吗、`accept` 循环到 `EAGAIN` 了吗。

## 6. 易错点

1. 把 `EAGAIN` 当错误直接关闭连接。
2. 阻塞 fd 配 ET：事件循环会卡在 `recv` 里，其他连接全部饿死。
3. ET 模式下 `accept` 不循环到 `EAGAIN`，一批新连接只接一个。
4. ET 模式下 `recv` 只读一次，剩余数据永远不再触发事件（本任务实测）。
5. 长期注册 `EPOLLOUT` 导致 `epoll_wait` 立刻返回、CPU 忙等。
6. 不处理 `EPOLLERR` / `EPOLLHUP`，连接异常时事件循环空转或漏关。
7. `select` 返回后忘记重建 `fd_set`，下一轮集合是错的。
8. `select` 的 `nfds` 传成 fd 数量而不是“最大 fd + 1”，高编号 fd 被漏掉。
9. `close` 前不 `EPOLL_CTL_DEL`，或事件批次里继续使用已关闭/已复用的 fd。
10. `epoll_wait` 返回 `EINTR` 没重试。
11. `accept4` 的新 fd 忘了设非阻塞，ET 模式下直接卡死。
12. 普通文件注册进 epoll，总是就绪，造成无意义的事件循环。

> **记忆点：** epoll 的两个高频事故是“ET 没读到 EAGAIN”和“EPOLLOUT 长期打开”；select 的高频事故是“集合被改写后没重建”。

## 7. 观测汇总

| 实验 | 实际结果 |
|---|---|
| 非阻塞空 listen_fd 上 `accept` | `-1`，`errno=11`（`EAGAIN`） |
| 非阻塞无数据 `recv` | `-1`，`errno=11`（`EAGAIN`） |
| 对端关闭后 `recv` | `0` |
| epoll 骨架 | `listen_fd=3`、`epfd=4`，客户端连接后 `conn_fd=5` 返回 `EPOLLIN` |
| LT，1 MiB，每次 1024 字节 | 1025 个事件，累计 1048576 字节 |
| ET，1 MiB，每次 1024 字节 | 3 个事件后停止，累计 3072 字节 |
| ETFIX（ET + 读到 EAGAIN），1 MiB | 4 个事件，累计 1048576 字节 |
| `EAGAIN == EWOULDBLOCK` | 本机为真 |

> **记忆点：** 这组实验的核心结论：非阻塞把“等待”变成 `EAGAIN`；LT 靠重复通知保证最终读完；ET 只给一次机会，必须自己读到 `EAGAIN`。
