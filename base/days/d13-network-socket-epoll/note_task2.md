# D13 任务 2：UDP 与字节序

> 环境：WSL2 Ubuntu 24.04，g++ 13.3.0，strace。
> 代码目录：[code/](code/)，源码 [udp_echo_server.cpp](code/udp_echo_server.cpp)、[udp_client.cpp](code/udp_client.cpp)、[byte_order.cpp](code/byte_order.cpp)。
> 本笔记覆盖任务 2.1（UDP echo）、2.2（字节序）、2.3（地址转换）；标“实测”的内容均来自本机编译、运行和 `strace`。

## 0. 速查

- UDP 服务端：`socket(SOCK_DGRAM)` → `bind` → 循环 `recvfrom` / `sendto`，没有 `listen` / `accept`。
- UDP 客户端：`socket(SOCK_DGRAM)` → `sendto` → `recvfrom`，不需要 `connect`。
- UDP 保留**消息边界**：一次 `recvfrom` 只取一个数据报；TCP 是字节流，没有边界。
- 网络字节序是**大端**：16 位字段用 `htons`，32 位字段用 `htonl`。
- 地址转换首选 `inet_pton` / `inet_ntop`；`inet_addr` 无法区分 `255.255.255.255` 和错误。
- 结构体不能直接当网络报文发送：有填充字节、字节序和宽度差异。

> **记忆点：** UDP 是“带地址的一张张明信片”，TCP 是“一条连续的水管”；明信片有边界但会丢，水管不丢但没边界。

## 1. 任务 2.1：UDP echo

### 1.1 TCP 与 UDP 的调用时序对比

| 角色 | TCP | UDP |
|---|---|---|
| 服务端 | `socket` → `bind` → `listen` → `accept` → `recv`/`send` → `close` | `socket` → `bind` → 循环 `recvfrom`/`sendto` |
| 客户端 | `socket` → `connect` → `send`/`recv` → `close` | `socket` → `sendto`/`recvfrom` |

关键差异：

- UDP 没有连接状态，服务端不需要 `listen` / `accept`，客户端不需要 `connect`；
- 每个 `sendto` 都必须显式给出目标地址，`recvfrom` 会带回来源地址；
- UDP 没有“对端关闭”的 `recv == 0` 语义：`recvfrom` 返回 `0` 只表示收到一个**空数据报**；
- UDP 不会因为对端不存在而触发 `SIGPIPE`。

> **记忆点：** UDP 的每次收发都自带地址，没有连接可建可断；服务端只 `bind` 一次，客户端每次 `sendto` 都要说清发给谁。

### 1.2 服务端实现要点

```cpp
const int sockfd = socket(AF_INET, SOCK_DGRAM, 0);   // 数据报，不是 SOCK_STREAM
bind(sockfd, ...);                                   // 仍然需要本地地址

char buf[kBufSize];
while (true) {
    sockaddr_in peer{};
    socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
    ssize_t n = recvfrom(sockfd, buf, sizeof(buf), 0,
                         reinterpret_cast<sockaddr*>(&peer), &peer_len);
    // n < 0：EINTR 重试，其他 ICMP 错误继续；n == 0 是合法空数据报
    sendto(sockfd, buf, static_cast<std::size_t>(n), 0,
           reinterpret_cast<const sockaddr*>(&peer), peer_len);
}
```

几个容易错的地方：

- `recvfrom` 的第 5、6 个参数是**输出**：来源地址和它的长度指针。`peer_len` 必须是 `socklen_t` 变量并取地址，不能把 `sizeof(peer)` 强转成指针；
- 回显必须用 `sendto`，因为 socket 没有 `connect`，`send` 不知道发给谁；
- UDP 一个 `sendto` 对应一个数据报，**没有部分写**，不能套 TCP 的 `send_all` 循环；
- 缓冲区取 65535，覆盖 IPv4 UDP 最大载荷 65507 字节，避免截断合法数据报；
- UDP socket 上可能收到之前 `sendto` 引发的 ICMP 错误（如 `ECONNREFUSED`），一般 `perror` 后继续服务，不要因一次错误退出。

实测服务端日志：

```text
udp echo server bound to 0.0.0.0:9002
datagram: 5 bytes from 127.0.0.1:54127
datagram: 9 bytes from 127.0.0.1:52587
datagram: 0 bytes from 127.0.0.1:41337
datagram: 60000 bytes from 127.0.0.1:33422
```

> **记忆点：** `recvfrom` 的 `addrlen` 是“值-结果指针”，必须传 `&peer_len`；UDP 回显用 `sendto`，一次一条，不能拆成部分写。

### 1.3 客户端实现要点

```cpp
// 不需要 connect
sendto(sockfd, message.data(), message.size(), 0,
       reinterpret_cast<const sockaddr*>(&server), sizeof(server));

sockaddr_in peer{};
socklen_t peer_len = sizeof(peer);
ssize_t n = recvfrom(sockfd, buf, sizeof(buf), 0,
                     reinterpret_cast<sockaddr*>(&peer), &peer_len);
```

- 一次 `sendto` 发一个数据报；一次 `recvfrom` 收一个数据报，UDP 会保留边界；
- `recvfrom` 返回 `0` 是合法空数据报，不是 EOF；
- 用 `recvfrom` 带回的 `peer` + `inet_ntop` 打印实际对端地址；
- IPv4 UDP 单条数据报最大载荷 65507 字节，超过应直接报错，而不是让 `sendto` 返回 `EMSGSIZE`。

实测：

```text
$ ./udp_client 127.0.0.1 9002
sent: 5 bytes
echo: hello
server: 127.0.0.1:9002

$ ./udp_client 127.0.0.1 9002 ''
sent: 0 bytes
echo:
server: 127.0.0.1:9002

$ ./udp_client 127.0.0.1 9002 <65508 字节>
message too large for a single IPv4 UDP datagram: 65508 > 65507 bytes
```

> **记忆点：** UDP 客户端不 `connect`，用 `sendto` 指定目标、`recvfrom` 取来源；`recvfrom == 0` 是空数据报，不是连接关闭。

### 1.4 实验一：UDP 没有粘包，一次收一条

同一客户端连续 `sendto` 三条消息 `"A"`、`"BB"`、`"CCC"`，服务端连续 `recvfrom`：

```text
datagram: 1 bytes from 127.0.0.1:39047
datagram: 2 bytes from 127.0.0.1:39047
datagram: 3 bytes from 127.0.0.1:39047
```

客户端也正好收到三次，每次一个数据报：

```text
recvfrom -> 1 b'A' from ('127.0.0.1', 9003)
recvfrom -> 2 b'BB' from ('127.0.0.1', 9003)
recvfrom -> 3 b'CCC' from ('127.0.0.1', 9003)
```

TCP 对照实验：客户端连续 `sendall("A")`、`sendall("BB")`、`sendall("CCC")`，`strace` 下服务端一次 `recv` 就把三条全读走了：

```text
recvfrom(4, "ABBCCC", 4096, 0, NULL, NULL) = 6
```

结论：UDP 的数据报边界由协议保留；TCP 只保证字节顺序，不保证消息边界，三次写可能被合并成一次读（任务 5 的粘包/拆包）。

> **记忆点：** “粘包”不是 TCP 的 bug，是字节流没有边界；UDP 有边界，但可能丢包、乱序，两种问题不能混为一谈。

### 1.5 实验二：大数据报与 `MSG_TRUNC`

临时实验：接收缓冲区 1024 字节，发送一个 5000 字节的数据报。

```cpp
// 第一次：flags = 0
n = recvfrom(rx, small, sizeof(small), 0, ...);
// 第二次：flags = MSG_TRUNC
n = recvfrom(rx, small, sizeof(small), MSG_TRUNC, ...);
```

实测：

```text
flags=0   : n=1024 (buffer=1024)
MSG_TRUNC : n=5000 (buffer=1024)
```

- 不带 `MSG_TRUNC`：`recvfrom` 返回实际拷贝进缓冲区的字节数 1024，**数据报剩余部分被丢弃**，调用方不知道原数据报有多大；
- 带 `MSG_TRUNC`：返回值变成数据报的**真实长度** 5000，但缓冲区里仍然只有前 1024 字节，数据依然被截断；
- 想完整接收，缓冲区至少要有最大数据报那么大（IPv4 UDP 约 65507 字节）。

> **记忆点：** `MSG_TRUNC` 只把“真实长度”告诉你，不会把数据还给你；要避免截断，缓冲区必须够大。

### 1.6 实验三：UDP 丢包时客户端会知道吗

**无连接客户端**（本任务的 `udp_client`）：服务端不存在时，`sendto` 通常仍会成功，之后的 `recvfrom` 一直阻塞：

```text
$ timeout 1 ./udp_client 127.0.0.1 9098 hello
exit=124        # 一直等到被 timeout 杀掉
```

**已 `connect` 的 UDP**：内核会把 ICMP port unreachable 作为错误返回给下一次收发：

```text
connected UDP recv -> ConnectionRefusedError 111 Connection refused
unconnected UDP recvfrom -> timeout (无丢包/无服务端反馈)
```

结论：UDP 没有 ACK 和重传，发送方**默认不知道**数据报是否到达；只有 `connect` 过的 UDP 才可能借 ICMP 看到“本地端口不可达”这类错误。要做可靠传输，必须在应用层加超时、序号和重传。

> **记忆点：** UDP 的 `sendto` 成功只代表“交给内核了”，不代表对方收到；不 `connect` 时连 ICMP 错误都收不到，只能靠自己设超时。

## 2. 任务 2.2：字节序

### 2.1 判断主机字节序

```cpp
const std::uint16_t one = 1;
const auto bytes = to_bytes(one);   // std::bit_cast<std::array<unsigned char, 2>>
bool little = (bytes[0] == 1);
```

实测输出：

```text
host endianness: little-endian
  uint16_t 1: 01 00
```

`1` 的低字节 `0x01` 放在低地址，说明本机是**小端（little-endian）**；反过来如果输出 `00 01`，就是大端。

> **记忆点：** 判断方法：`uint16_t 1` 的第一个字节是 `01` 就是小端，是 `00` 就是大端。

### 2.2 `htons` / `htonl` 实测

```text
htons(0x1234) = 0x3412
  host order   : 34 12
  network order: 12 34

htonl(0x12345678) = 0x78563412
  host order   : 78 56 34 12
  network order: 12 34 56 78
```

- `htons` 处理 16 位（port），`htonl` 处理 32 位（IPv4 地址、长度字段等）；
- 在小端机上，返回值看起来“字节反过来”了，但内存里正好变成大端顺序；
- 在大端机上，这两个函数是空操作。

对应的反向函数是 `ntohs` / `ntohl`，用于把网络序转回主机序（打印端口、比较少用）。

> **记忆点：** `htons` 换 16 位、`htonl` 换 32 位；小端机上数值“看着反了”，内存里的字节序才是网络要的大端。

### 2.3 为什么端口必须 `htons`、32 位长度必须 `htonl`

网络协议规定多字节字段使用**大端**（network byte order）。本机是小端，直接赋值会让接收方读到字节颠倒的值。任务 1 里客户端曾漏写 `htons`：

```cpp
addr.sin_port = 9988;                       // 错
// 9988 = 0x2704，小端内存是 04 27，对方按网络序读成 0x0427 = 1063
addr.sin_port = htons(9988);                // 对
```

实测现象：服务端监听 9988 时客户端 `ECONNREFUSED`，改监听 1063 才连上。同理，自己设计的协议里 32 位长度字段要 `htonl`，接收端 `ntohl`。

> **记忆点：** 字段多少位就用对应的转换函数：16 位 `htons/ntohs`，32 位 `htonl/ntohl`；漏掉不会编译报错，只会连错端口或解析出荒谬的长度。

### 2.4 为什么不能把 `struct` 直接 `send`

`byte_order.cpp` 里 dump 了一个 `sockaddr_in`：

```text
sockaddr_in{AF_INET, 9000, 127.0.0.1}: 02 00 23 28 7f 00 00 01 00 00 00 00 00 00 00 00
```

逐段看：

| 字节 | 字段 | 说明 |
|---|---|---|
| `02 00` | `sin_family = AF_INET` | **主机字节序**（小端），不是网络序 |
| `23 28` | `sin_port = htons(9000)` | 网络序：0x2328 = 9000 |
| `7f 00 00 01` | `sin_addr = 127.0.0.1` | 网络序 |
| `00 00 00 00 00 00 00 00` | `sin_zero` | 填充字节 |

直接把结构体发到网络有三个问题：

1. **填充字节**：不同编译器/平台的成员对齐和 `sin_zero` 处理可能不同；
2. **字节序**：同一字段在不同主机上内存表示不同；
3. **宽度**：`int`、`long`、枚举大小都可能随平台变化。

正确做法：协议字段逐个序列化，或者用固定宽度整数（`uint16_t` / `uint32_t`）+ `memcpy` 明确布局，收发两端约定好字节序。

> **记忆点：** struct 里可能混着主机序字段（`sin_family`）和网络序字段（`sin_port`/`sin_addr`），还有填充；跨机传输必须按字段序列化，不能整块 `send`。

## 3. 任务 2.3：地址转换

### 3.1 `inet_addr` / `inet_pton` / `inet_ntop` 对比

| 函数 | 方向 | 失败返回值 | 备注 |
|---|---|---|---|
| `inet_addr` | 字符串 → `in_addr_t` | `INADDR_NONE`（`0xFFFFFFFF`） | 无法区分 `255.255.255.255` 和格式错误，已不推荐 |
| `inet_pton` | 字符串 → 二进制 | `1` 成功 / `0` 格式错 / `-1` 系统错 | 首选，支持 IPv4/IPv6 |
| `inet_ntop` | 二进制 → 字符串 | `nullptr` | 首选，需要传入缓冲区大小 |

实测输出：

```text
inet_pton("127.0.0.1") = 1
  in_addr bytes: 7f 00 00 01
inet_pton("999.1.1.1") = 0
inet_ntop(...) = 192.168.1.10
inet_addr("127.0.0.1") = 0x100007f          # 即 0x0100007f，主机序数值
inet_addr("255.255.255.255") == INADDR_NONE: true
inet_addr("999.1.1.1")       == INADDR_NONE: true
```

`inet_addr` 的两个结果都是 `INADDR_NONE`，调用方无法区分“广播地址”和“写错了”；`inet_pton` 用 `1/0/-1` 三种返回值明确区分成功、格式错误、系统错误。

> **记忆点：** 新代码统一用 `inet_pton`/`inet_ntop`；`inet_addr` 的 `INADDR_NONE` 既表示 `255.255.255.255` 也表示失败，是设计缺陷。

### 3.2 `sockaddr_in` 各字段

```cpp
sockaddr_in addr{};
addr.sin_family = AF_INET;                       // 地址族，主机字节序
addr.sin_port = htons(port);                     // 端口，网络字节序
addr.sin_addr.s_addr = htonl(INADDR_ANY);        // IPv4 地址，网络字节序
// 或
inet_pton(AF_INET, host, &addr.sin_addr);        // 客户端填目标地址
```

- `sin_family` 必须是 `AF_INET`，它告诉内核按 IPv4 解释后面的字段；
- `sin_port` 用 `htons`；
- `sin_addr.s_addr` 用 `htonl`，或由 `inet_pton` 直接填网络序；
- `INADDR_ANY`（`0.0.0.0`）表示监听本机所有网卡，只用于服务端 `bind`；
- `sin_zero` 是保留/填充，通常 `{}` 初始化时清零。

> **记忆点：** `sockaddr_in` 里只有 `sin_family` 是主机序，`sin_port` 和 `sin_addr` 都是网络序；`INADDR_ANY` 只属于 `bind`。

### 3.3 `sockaddr_storage`

`sockaddr_in` 只有 IPv4 的 16 字节，存不下 IPv6 的 `sockaddr_in6`（28 字节）或其他地址族。`sockaddr_storage` 是一个足够大的通用容器：

```cpp
sockaddr_storage storage{};
socklen_t len = sizeof(storage);
accept(listen_fd, reinterpret_cast<sockaddr*>(&storage), &len);
// 根据 storage.ss_family 判断 AF_INET 还是 AF_INET6，再转成对应结构
```

- `accept` / `recvfrom` / `getpeername` 都可以用它接收任意地址族；
- 取到后先看 `ss_family`，再 `reinterpret_cast` 成 `sockaddr_in` 或 `sockaddr_in6`；
- 本任务固定 IPv4，直接用 `sockaddr_in` 即可，但写通用代码时应该用 `sockaddr_storage`。

> **记忆点：** `sockaddr_storage` 是“能装下任何地址族的盒子”，用前先看 `ss_family` 再转具体结构；只支持 IPv4 时用 `sockaddr_in` 就够。

## 4. 易错点

1. `recvfrom` 的 `addrlen` 是 `socklen_t*`，必须传 `&peer_len`，不能写 `(socklen_t*)sizeof(addr)`。
2. UDP 回显用 `sendto`，不能在没有 `connect` 的 socket 上用 `send`。
3. UDP 没有部分写，不要套 `send_all` 循环；一个 `sendto` 就是一条数据报。
4. `recvfrom == 0` 是空数据报，不是对端关闭。
5. `close(sockfd)` 不能写在收发循环里。
6. 端口漏 `htons`、32 位字段漏 `htonl`，编译不报错但通信必错。
7. `inet_addr` 无法区分 `255.255.255.255` 和格式错误，统一改用 `inet_pton`。
8. 结构体直接 `send` 会带上填充字节和主机序，必须按字段序列化。
9. UDP 的 `sendto` 成功不代表送达；不 `connect` 时连 ICMP 错误都收不到。
10. 接收缓冲区小于数据报时数据会被截断；`MSG_TRUNC` 只能告诉你真实长度，不能恢复数据。

> **记忆点：** UDP 侧最容易犯的是“把 TCP 的 `send_all`、`recv==0` 语义照搬过来”；字节序侧最容易犯的是“漏 `htons`/`htonl`”，两者都不会被编译器和警告发现。

## 5. 观测汇总

| 实验 | 实际结果 |
|---|---|
| 连续发送 3 条 UDP 数据报 | 服务端 3 次 `recvfrom`，分别收到 1 / 2 / 3 字节 |
| 连续发送 3 条 TCP 数据 | `strace` 一次 `recvfrom` 收到 `"ABBCCC"`，共 6 字节 |
| 5000 字节数据报 + 1024 缓冲区 | `flags=0` 返回 1024；`MSG_TRUNC` 返回 5000，数据仍截断 |
| 服务端不存在，无连接 UDP | 客户端阻塞，`timeout` 杀掉后 `exit=124` |
| 服务端不存在，已 `connect` UDP | 下一次 `recv` 得到 `ECONNREFUSED`（111） |
| 本机字节序 | little-endian，`uint16_t 1` 内存为 `01 00` |
| `htons(0x1234)` / `htonl(0x12345678)` | `0x3412` / `0x78563412`，内存字节分别变成网络序 |
| `inet_pton` 合法 / 非法 | `1` / `0` |
| `inet_addr("255.255.255.255")` / 非法输入 | 都等于 `INADDR_NONE` |
| `sockaddr_in{AF_INET,9000,127.0.0.1}` | `02 00 23 28 7f 00 00 01` + 8 字节填充 |

> **记忆点：** 这组实验的核心结论只有两句：UDP 保留边界、TCP 不保留；主机字节序与网络字节序不一致时，所有多字节协议字段都必须显式转换。
