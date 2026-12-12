#include <iostream>

class Base {
public:
    Base() {
        std::cout << "Base ctor body -> ";
        who();
    }
    virtual ~Base() {
        std::cout << "Base dtor body -> ";
        who();
    }
    virtual void who() const { std::cout << "Base::who\n"; }
};

class Derived : public Base {
public:
    Derived() {
        std::cout << "Derived ctor body -> ";
        who();
    }
    ~Derived() override {
        std::cout << "Derived dtor body -> ";
        who();
    }
    void who() const override { std::cout << "Derived::who\n"; }
};

int main() {
    std::cout << "== constructing ==\n";
    Derived d;
    std::cout << "== destroying ==\n";
}
