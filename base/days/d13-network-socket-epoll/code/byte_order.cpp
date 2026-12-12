// 字节序与地址转换演示（D13 任务 2.2 / 2.3）
//
// 1) 判断主机字节序；
// 2) 对比 htons / htonl 前后的值；
// 3) 按内存地址顺序打印字节；
// 4) 对比 inet_addr / inet_pton / inet_ntop；
// 5) dump 一个 sockaddr_in，观察各字段的字节序。

#include <arpa/inet.h>
#include <netinet/in.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>

namespace {

// 把对象按内存中的字节顺序复制到数组里（C++20 std::bit_cast）。
template <typename T>
std::array<unsigned char, sizeof(T)> to_bytes(const T& value) {
    return std::bit_cast<std::array<unsigned char, sizeof(T)>>(value);
}

template <std::size_t N>
void print_bytes(const char* label, const std::array<unsigned char, N>& bytes) {
    std::cout << label << ':';
    for (const unsigned char b : bytes) {
        std::cout << ' ' << std::hex << std::setw(2) << std::setfill('0')
                  << static_cast<unsigned int>(b);
    }
    std::cout << std::dec << '\n';
}

}  // namespace

int main() {
    // 1. 主机字节序：uint16_t 1 在内存里的第一个字节是 1 还是 0？
    const std::uint16_t one = 1;
    const auto one_bytes = to_bytes(one);
    std::cout << "host endianness: "
              << ((one_bytes[0] == 1) ? "little-endian" : "big-endian") << '\n';
    print_bytes("  uint16_t 1", one_bytes);

    // 2. 端口：htons 前后
    const std::uint16_t port_host = 0x1234;
    const std::uint16_t port_net = htons(port_host);
    std::cout << "htons(0x1234) = 0x" << std::hex << port_net << std::dec << '\n';
    print_bytes("  host order   ", to_bytes(port_host));
    print_bytes("  network order", to_bytes(port_net));

    // 3. 32 位字段：htonl 前后
    const std::uint32_t word_host = 0x12345678;
    const std::uint32_t word_net = htonl(word_host);
    std::cout << "htonl(0x12345678) = 0x" << std::hex << word_net << std::dec << '\n';
    print_bytes("  host order   ", to_bytes(word_host));
    print_bytes("  network order", to_bytes(word_net));

    // 4. 地址转换
    in_addr v4{};
    std::cout << "inet_pton(\"127.0.0.1\") = "
              << inet_pton(AF_INET, "127.0.0.1", &v4) << '\n';
    print_bytes("  in_addr bytes", to_bytes(v4.s_addr));

    std::cout << "inet_pton(\"999.1.1.1\") = "
              << inet_pton(AF_INET, "999.1.1.1", &v4) << '\n';

    inet_pton(AF_INET, "192.168.1.10", &v4);
    char text[INET_ADDRSTRLEN] = {};
    const char* ntop = inet_ntop(AF_INET, &v4, text, static_cast<socklen_t>(sizeof(text)));
    std::cout << "inet_ntop(...) = " << (ntop == nullptr ? "<null>" : text) << '\n';

    const in_addr_t a1 = inet_addr("127.0.0.1");
    const in_addr_t a2 = inet_addr("255.255.255.255");
    const in_addr_t a3 = inet_addr("999.1.1.1");
    std::cout << std::boolalpha;
    std::cout << "inet_addr(\"127.0.0.1\") = 0x" << std::hex << a1 << std::dec << '\n';
    std::cout << "inet_addr(\"255.255.255.255\") == INADDR_NONE: "
              << (a2 == INADDR_NONE) << '\n';
    std::cout << "inet_addr(\"999.1.1.1\")       == INADDR_NONE: "
              << (a3 == INADDR_NONE) << '\n';

    // 5. sockaddr_in 的内存布局
    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_port = htons(9000);
    inet_pton(AF_INET, "127.0.0.1", &sin.sin_addr);
    print_bytes("sockaddr_in{AF_INET, 9000, 127.0.0.1}", to_bytes(sin));

    return 0;
}
