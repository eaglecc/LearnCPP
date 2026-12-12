// 失败实验：抽象类不能直接实例化。
class Shape {
public:
    virtual ~Shape() = default;
    virtual double area() const = 0;
    virtual const char* name() const = 0;
};

int main() {
    Shape s;  // 错误：Shape 是抽象类
}
