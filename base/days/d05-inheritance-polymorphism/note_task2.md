# D05 任务 2：虚函数、`override` / `final`、纯虚类

> 环境：WSL2 Ubuntu 24.04，g++ 13.3.0。
> 代码目录：[code/](code/)
> 下面的输出和报错均来自实际编译、运行；失败实验只用来记录错误，不进 CMake。

## 0. 速查

- 非虚函数按**静态类型**绑定；虚函数通过**指针或引用**调用时按**动态类型**绑定。
- 多态生效三条件：基类函数 `virtual`、通过基类指针 / 引用调用、派生类签名一致地重写。
- `override` 让编译器检查“签名是否真的对上了”；漏写 `override` 且签名写错，会静默退化成名称隐藏。
- `final` 修饰类 → 禁止继承；修饰虚函数 → 禁止继续重写。
- 纯虚函数 `= 0` 让类成为抽象类；抽象类不能实例化，但可以有数据成员、普通成员函数和指针 / 引用。
- 构造函数 / 析构函数里调用虚函数，只会派发到**当前正在构造 / 析构的那一层**。
- 多态容器存 `Shape*`，通过基类指针 `delete` 要求基类析构是 `virtual`。

> **记忆点：** 虚函数不是“自动多态”，它只是候选；真正决定调谁的是“这次调用看到的对象动态类型”，而按值对象已经把动态类型切掉了。

## 1. 文件清单

| 文件 | 内容 | 结果 |
|---|---|---|
| `virtual_dispatch.cpp` | 非虚 / 虚函数、指针 / 引用 / 按值三路对照 | 编译运行成功，零警告 |
| `fail_override.cpp` | 漏写 `const` 却写 `override` | 编译失败（预期） |
| `override_hiding.cpp` | 同样的错误签名、去掉 `override` | 裸编译通过；`-Wall` 给出警告 |
| `fail_final_class.cpp` | 继承 `final` 类 | 编译失败（预期） |
| `fail_final_function.cpp` | 重写 `final` 虚函数 | 编译失败（预期） |
| `fail_abstract.cpp` | 实例化抽象类 | 编译失败（预期） |
| `pure_virtual.cpp` | 纯虚函数、抽象类指针、部分实现仍是抽象类 | 编译运行成功，零警告 |
| `ctor_dtor_virtual.cpp` | 构造 / 析构函数里的虚调用 | 编译运行成功，零警告 |
| `poly_container.cpp` | `std::vector<Shape*>` 多态容器 | 编译运行成功，零警告 |

## 2. 静态绑定与动态绑定

### 2.1 没有 `virtual`：静态绑定

```cpp
class StaticBase {
public:
    void who() const { std::cout << "StaticBase::who\n"; }
};

class StaticDerived : public StaticBase {
public:
    void who() const { std::cout << "StaticDerived::who\n"; }
};

StaticDerived sd;
StaticBase* sp = &sd;
sp->who();   // 静态类型 StaticBase*
sd.who();    // 静态类型 StaticDerived
StaticBase& sr = sd;
sr.who();    // 静态类型 StaticBase&
```

实际输出：

```text
== 没有 virtual ==
StaticBase::who
StaticDerived::who
StaticBase::who
```

三个调用点分别按**指针 / 引用的静态类型**选函数：`sp` 和 `sr` 的静态类型都是 `StaticBase`，所以在**编译期**就定死调用 `StaticBase::who`，对象实际是 `StaticDerived` 也没用。这就是静态绑定。

> **记忆点：** 非虚函数的版本看“你怎么拿到这个对象”（指针 / 引用的静态类型），不看对象本身是什么。

### 2.2 加上 `virtual`：动态绑定

```cpp
class Base {
public:
    virtual void who() const { std::cout << "Base::who\n"; }
    virtual ~Base() = default;
};

class Derived : public Base {
public:
    void who() const override { std::cout << "Derived::who\n"; }
};

void call_by_ref(const Base& r) { r.who(); }
void call_by_value(Base b) { b.who(); }

Derived d;
Base* p = &d;
Base& r = d;
Base b = d;
```

实际输出：

```text
== 有 virtual ==
Derived::who
Derived::who
Base::who
Derived::who
Base::who
```

逐行对应：

| 调用 | 结果 | 原因 |
|---|---|---|
| `p->who()` | `Derived::who` | 指针 + 虚函数，按动态类型派发 |
| `r.who()` | `Derived::who` | 引用 + 虚函数，按动态类型派发 |
| `b.who()` | `Base::who` | `b` 是按值切出来的独立 `Base` 对象，动态类型就是 `Base` |
| `call_by_ref(d)` | `Derived::who` | 形参是 `const Base&`，保留动态类型 |
| `call_by_value(d)` | `Base::who` | 形参是 `Base`，发生切片 |

多态生效的条件：

1. 基类函数声明为 `virtual`；
2. 通过基类的**指针或引用**调用；
3. 派生类以相同签名重写（本文件用 `override` 保证）。

三者缺一不可。`Base b = d;` 连对象本身都只剩 `Base` 部分，再虚也没有动态类型可派发。

> **记忆点：** 多态需要“虚函数 + 指针 / 引用 + 签名一致的重写”；按值传参会切片，等于把动态类型扔掉。

## 3. `override` 与 `final`

### 3.1 签名不符 + `override`：硬错误

`fail_override.cpp` 中 `Base::who` 是 `const`，派生类漏了 `const`：

```cpp
class Derived : public Base {
public:
    void who() override {}  // 错误：Base::who 是 const
};
```

实际报错：

```text
fail_override.cpp:10:10: error: ‘void Derived::who()’ marked ‘override’, but does not override
   10 |     void who() override {}
      |          ^~~
fail_override.cpp:4:18: warning: ‘virtual void Base::who() const’ was hidden [-Woverloaded-virtual=]
    4 |     virtual void who() const {}
      |                  ^~~
note:   by ‘void Derived::who()’
```

两行合起来说明：`Derived::who` 没有重写任何函数（`error`），反而把基类 `who` 隐藏了（`warning`）。`override` 的价值就是把这个“悄悄隐藏”变成编译错误。

> **记忆点：** `override` 是签名检查器：对不上就报错，而不是让你带着一个隐藏版本的函数继续跑。

### 3.2 签名不符但不写 `override`：静默隐藏

`override_hiding.cpp` 保留同样的错误签名、去掉 `override`：

```cpp
class Derived : public Base {
public:
    void who() { std::cout << "Derived::who (non-const)\n"; }  // 隐藏，不是重写
};

Derived d;
Base* p = &d;
p->who();  // Base::who
d.who();   // Derived::who (non-const)
```

裸编译并运行：

```text
Base::who
Derived::who (non-const)
```

`Derived::who` 只是一个同名、但参数列表不同的**新函数**，把 `Base::who` 隐藏了；通过 `Base*` 调用仍然进入 `Base::who`，多态完全没发生。

不过 GCC 13 的 `-Wall` 会给出提示：

```text
override_hiding.cpp:6:18: warning: ‘virtual void Base::who() const’ was hidden [-Woverloaded-virtual=]
   6 |     virtual void who() const { ... }
     |                  ^~~
note:   by ‘void Derived::who()’
```

也就是说，“不报错”要小心表述：

- 不加警告选项：编译通过，问题静默留下；
- `-Wall`：给出 `-Woverloaded-virtual` 警告；
- `-Wall -Werror`（本仓库的严格构建）：警告升级为错误，构建失败。

但 `override` 仍然是更可靠的手段：它是语言层面的检查，不依赖编译器是否开了某条警告。对照实验用 `-Wno-overloaded-virtual` 编译时零警告通过，正说明这种写法只能靠人眼或 `override` 兜底。

> **记忆点：** 漏 `override` 不等于编译器永远沉默：GCC 的 `-Wall` 可能警告，但关掉警告就回到静默；`override` 不给你关掉的机会。

### 3.3 `final`

`final` 修饰类，禁止再被继承：

```cpp
class Leaf final { /* ... */ };
class Bad : public Leaf {};  // 错误
```

实际报错：

```text
fail_final_class.cpp:7:7: error: cannot derive from ‘final’ base ‘Leaf’ in derived type ‘Bad’
    7 | class Bad : public Leaf {};
      |       ^~~
```

`final` 修饰虚函数，禁止派生类继续重写：

```cpp
class Derived : public Base {
public:
    void who() const final {}
};

class Bad : public Derived {
public:
    void who() const override {}  // 错误
};
```

实际报错：

```text
fail_final_function.cpp:15:10: error: virtual function ‘virtual void Bad::who() const’ overriding final function
   15 |     void who() const override {}
      |          ^~~
note: overridden function is ‘virtual void Derived::who() const’
   10 |     void who() const final {}
```

| 写法 | 作用 |
|---|---|
| `class Leaf final : public Base` | 禁止别人继承 `Leaf` |
| `void who() const final` | 禁止派生类重写这个虚函数 |

`final` 不会让函数变虚或变非虚，它只是给“继续派生 / 继续重写”加一道编译期闸门。

> **记忆点：** `final` 关的是两扇不同的门：加在类上关“继承”，加在虚函数上关“重写”。

## 4. 纯虚函数与抽象类

`pure_virtual.cpp`：

```cpp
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

class Partial : public Shape {
public:
    double area() const override { return 0.0; }  // name() 仍未实现
};
```

用 `static_assert` 把“谁是抽象类”钉死在编译期：

```cpp
static_assert(std::is_abstract_v<Shape>);
static_assert(!std::is_abstract_v<Circle>);
static_assert(std::is_abstract_v<Partial>);
```

运行结果：

```text
Circle area=12.5664
```

- `Shape` 有纯虚函数，是抽象类；
- `Circle` 实现了全部纯虚函数，成为具体类，可以 `new`；
- `Partial` 只实现了 `area()`，`name()` 还是纯虚，所以仍然是抽象类。

抽象类不能直接实例化，`fail_abstract.cpp` 的实际报错：

```text
fail_abstract.cpp:10:11: error: cannot declare variable ‘s’ to be of abstract type ‘Shape’
   10 |     Shape s;
      |           ^
note:   because the following virtual functions are pure within ‘Shape’:
note:     ‘virtual double Shape::area() const’
note:     ‘virtual const char* Shape::name() const’
```

但抽象类可以有指针 / 引用（`Shape* p = new Circle(2.0);` 合法），可以有数据成员、普通成员函数、构造函数。抽象说的是“不能有完整对象”，不是“不能有类”。

> **记忆点：** 纯虚函数 `= 0` 把类标成“未完成”；派生类补全所有纯虚函数才“完工”，少一个就仍然抽象。

## 5. 构造函数 / 析构函数里的虚调用

`ctor_dtor_virtual.cpp`：基类和派生类的构造 / 析构函数体里都调用 `who()`。

```cpp
class Base {
public:
    Base() { std::cout << "Base ctor body -> "; who(); }
    virtual ~Base() { std::cout << "Base dtor body -> "; who(); }
    virtual void who() const { std::cout << "Base::who\n"; }
};

class Derived : public Base {
public:
    Derived() { std::cout << "Derived ctor body -> "; who(); }
    ~Derived() override { std::cout << "Derived dtor body -> "; who(); }
    void who() const override { std::cout << "Derived::who\n"; }
};
```

实际输出：

```text
== constructing ==
Base ctor body -> Base::who
Derived ctor body -> Derived::who
== destroying ==
Derived dtor body -> Derived::who
Base dtor body -> Base::who
```

解释：

- 执行 `Base` 构造函数体时，`Derived` 部分还没构造，对象的动态类型只能算 `Base` → `Base::who`；
- 执行 `Derived` 构造函数体时，基类部分和派生类部分都已就绪 → `Derived::who`；
- 执行 `Derived` 析构函数体时，`Derived` 部分还在 → `Derived::who`；
- 执行 `Base` 析构函数体时，`Derived` 部分已经析构 → 回到 `Base::who`。

机制上可以理解为：构造 / 析构过程中，对象的 vptr 会随着当前构造 / 析构的层次被逐层改写。所以“在基类构造函数里调用虚函数，希望它派发到派生类”一定不会成功；纯虚函数在这种情况下调用甚至是 UB（常见的 `pure virtual method called`）。

> **记忆点：** 构造 / 析构期间的虚调用只看“当前这一层构造到 / 析构到哪了”，派生类版本在构造函数体之前不可用、在析构函数体之后已失效。

## 6. 多态容器

`poly_container.cpp`：

```cpp
std::vector<Shape*> shapes;
shapes.push_back(new Circle(2.0));
shapes.push_back(new Rectangle(3.0, 4.0));

for (const Shape* s : shapes) {
    std::cout << s->name() << " area=" << s->area() << '\n';
}

for (Shape* s : shapes) {
    delete s;  // D9 会换成 unique_ptr
}
```

实际输出：

```text
Circle area=12.5664
Rectangle area=12
```

- 容器里存的是基类指针，`push_back` 时没有切片；
- 循环变量 `const Shape*` 的静态类型是基类，但 `name()` / `area()` 是虚函数，按动态类型派发；
- `delete s` 通过基类指针释放派生类对象，`Shape` 的析构必须是 `virtual`，否则是 UB（任务 3 会做非虚析构的对照实验）；
- 裸指针需要手动 `delete`，任务 6 会补上 `shape.h` / `shape.cpp`，D9 再换成 `std::unique_ptr<Shape>`。

如果写成 `std::vector<Shape>`，不仅会切片，抽象类根本不能作为完整对象存入容器。

> **记忆点：** 多态容器存“基类指针”，不存“基类对象”；释放时依赖虚析构，否则 `delete` 的行为是 UB。

## 7. 易错点

1. **以为有 `virtual` 就一定多态**：必须通过基类指针 / 引用调用；按值对象已经切片。
2. **以为 `p->who()` 会看 `p` 指向什么**：非虚函数只看 `p` 的静态类型。
3. **签名写错还写 `override`**：硬错误 `marked ‘override’, but does not override`。
4. **签名写错但漏写 `override`**：静默隐藏基类函数；GCC `-Wall` 可能给出 `-Woverloaded-virtual`，但不要依赖警告。
5. **把 `final` 加在类上还想继承**：`cannot derive from ‘final’ base`。
6. **把 `final` 加在函数上还想重写**：`overriding final function`。
7. **以为抽象类不能有数据成员 / 普通函数 / 指针**：都可以，只是不能定义完整对象。
8. **以为派生类实现了一个纯虚函数就自动具体化**：必须实现**全部**纯虚函数。
9. **在基类构造函数里调用虚函数期待派生类版本**：不会；此时派生类部分尚未构造。
10. **多态容器用 `delete` 但基类析构非虚**：UB，通常只析构基类部分；多态基类析构一律写 `virtual`。

## 8. 待复习

- 静态绑定和动态绑定分别由什么决定？非虚函数通过 `Base*` 调用会进哪个版本？
- 多态生效需要哪三个条件？按值传参为什么丢多态？
- 漏写 `override` 且签名写错时会发生什么？`override` 和 `-Woverloaded-virtual` 各起什么作用？
- `final` 修饰类和修饰虚函数分别限制什么？
- 纯虚函数和抽象类是什么关系？抽象类能有数据成员、普通成员函数、指针 / 引用吗？
- 派生类只实现部分纯虚函数时，还能实例化吗？怎么在编译期验证？
- 构造 / 析构函数里调用虚函数会派发到哪个版本？为什么？
- 多态容器为什么存 `Shape*` 而不是 `Shape`？`delete` 时对析构函数有什么要求？
