// 失败实验：final 修饰虚函数后，派生类不能再重写。
class Base {
public:
    virtual void who() const {}
    virtual ~Base() = default;
};

class Derived : public Base {
public:
    void who() const final {}
};

class Bad : public Derived {
public:
    void who() const override {}  // 错误：Derived::who 是 final
};

int main() {
    Bad b;
}
