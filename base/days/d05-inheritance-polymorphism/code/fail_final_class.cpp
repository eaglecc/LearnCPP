// 失败实验：final 修饰派生类后，不能再被继承。
class Leaf final {
public:
    virtual ~Leaf() = default;
};

class Bad : public Leaf {};  // 错误：Leaf 是 final

int main() {
    Bad b;
}
