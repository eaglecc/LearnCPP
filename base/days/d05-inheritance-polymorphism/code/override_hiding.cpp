#include <iostream>

// 对照实验：同样的错误签名，去掉 override —— 编译通过，但多态悄悄失效。
class Base {
public:
    virtual void who() const { std::cout << "Base::who\n"; }
    virtual ~Base() = default;
};

class Derived : public Base {
public:
    void who() { std::cout << "Derived::who (non-const)\n"; }  // 不同签名：隐藏，不是重写
};

int main() {
    Derived d;
    Base* p = &d;

    p->who();  // 走 Base::who：Derived::who 没有重写它
    d.who();   // 直接调用 Derived::who
}
