// 失败实验：签名漏了 const，却写了 override，编译器直接报错。
class Base {
public:
    virtual void who() const {}
    virtual ~Base() = default;
};

class Derived : public Base {
public:
    void who() override {}  // 错误：Base::who 是 const，这里不是
};

int main() {
    Derived d;
}
