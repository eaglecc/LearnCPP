#include <iostream>

// ---------- 2.1 没有 virtual：静态绑定 ----------
class StaticBase {
public:
    void who() const { std::cout << "StaticBase::who\n"; }
};

class StaticDerived : public StaticBase {
public:
    void who() const { std::cout << "StaticDerived::who\n"; }
};

// ---------- 2.2 有 virtual：动态绑定 ----------
class Base {
public:
    virtual void who() const { std::cout << "Base::who\n"; }
    virtual ~Base() = default;
};

class Derived : public Base {
public:
    void who() const override { std::cout << "Derived::who\n"; }
};

void call_by_ref(const Base& r) {
    r.who();
}

void call_by_value(Base b) {
    b.who();
}

int main() {
    std::cout << "== 没有 virtual ==\n";
    StaticDerived sd;
    StaticBase* sp = &sd;
    sp->who();  // 静态类型 StaticBase*：调 StaticBase::who
    sd.who();   // 静态类型 StaticDerived：调 StaticDerived::who
    StaticBase& sr = sd;
    sr.who();   // 引用也一样：静态类型 StaticBase&，调 StaticBase::who

    std::cout << "== 有 virtual ==\n";
    Derived d;
    Base* p = &d;  // 指针：动态绑定
    Base& r = d;   // 引用：动态绑定
    Base b = d;    // 按值：切片，静态绑定

    p->who();          // Derived::who
    r.who();           // Derived::who
    b.who();           // Base::who（b 是独立 Base 对象）
    call_by_ref(d);    // Derived::who
    call_by_value(d);  // Base::who
}
