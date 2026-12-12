#include <iostream>
#include <type_traits>

class Shape {
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;
    virtual const char* name() const = 0;
};

class Circle : public Shape {
public:
    explicit Circle(double radius) : radius_(radius) {}

    double area() const override { return 3.141592653589793 * radius_ * radius_; }
    const char* name() const override { return "Circle"; }

private:
    double radius_;
};

// 只实现了 area()，name() 仍是纯虚 —— Partial 还是抽象类。
class Partial : public Shape {
public:
    double area() const override { return 0.0; }
};

int main() {
    static_assert(std::is_abstract_v<Shape>);
    static_assert(!std::is_abstract_v<Circle>);
    static_assert(std::is_abstract_v<Partial>);

    Shape* p = new Circle(2.0);  // 抽象类可以定义指针 / 引用
    std::cout << p->name() << " area=" << p->area() << '\n';
    delete p;
}
