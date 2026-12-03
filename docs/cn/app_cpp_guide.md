# 应用层 C++ 限制性指南

> 上层（app / 业务）写 C++ 前的限制性建议与推荐做法。
>
> This is a reference guide only.

| 项 | 内容 |
| :--- | :--- |
| **读者** | 在 app / 业务上层用 C++ 写业务的人 |
| **前置** | [coding_style.md](coding_style.md) · [service_spec.md](service_spec.md) |
| **相关** | [fast_path.md](fast_path.md) · [runtime_services.md](runtime_services.md) |

---

## 目录

1. [语言选型](#1-语言选型)
2. [定容标准库积木](#2-定容标准库积木)
3. [编码规范分档](#3-编码规范分档)
   - [推荐](#推荐)
   - [少用](#少用)
   - [非必要不用](#非必要不用)
   - [禁止（仓规）](#禁止仓规)

---

## 1. 语言选型

上层推荐使用 C++ 而非 C：C 在业务层暴露的问题和麻烦远大于 C++ 语言本身，且 C++ 写业务层有大量隐性优势（容器、类型安全、RAII 风格资源管理）。

---

## 2. 定容标准库积木

仓库不再随仓或按需引入第三方 C++ 模板库。上层只用不会分配的原生 `std::` 类型，或在 C 数组上写小型定容封装。

| # | 类型 | 示例 | 用途 |
|---|------|------|------|
| 1 | `std::array<T,N>` | `std::array<int,4> a{1,2,3,4};` | 固定长度、无堆、可 constexpr |
| 2 | `std::optional<T>` | `std::optional<int> o = 42; if(o) int v = *o;` | 显式表达可有可无，替代哨兵值 |
| 3 | `std::bitset<N>` | `std::bitset<8> bs; bs.set(0); bs.test(0);` | 定容标志位 |
| 4 | `std::tuple` / `std::pair` | `auto t = std::make_pair(1, 2.0f);` | 小型定长聚合 |
| 5 | `std::string_view` | `std::string_view sv = "hi";` | 非拥有只读视图（C++17） |
| 6 | `std::chrono` | `std::chrono::milliseconds(1000);` | 带类型的时间间隔，少量使用 |
| 7 | C 数组 + 长度 | `uint8_t buf[64]; size_t len;` | 所有权/生命周期清晰时的简单缓冲 |
| 8 | 项目定容类型 | `struct ring { T buf[N]; uint16_t head, tail; };` | 按设备裁剪的队列/栈/列表，无堆 |

**不要用动态容器**（`std::vector`、`std::map`、`std::string`、`std::list`、`std::deque`、`std::function`）写嵌入式代码：它们可能分配、造成碎片，并拉入较大的运行时支持。`std::function` 仅可用于 PC 侧工具。

---

## 3. 编码规范分档

### 推荐

- **用 `constexpr` 声明常量** — 编译期求值、少占可变 RAM、配置错误更早暴露
- **大量使用引用** — 避免无意义拷贝与所有权模糊，接口传参优先 `T&` / `const T&`
- **使用 lambda 表达式** — 局部回调清晰、可捕获上下文；捕获列表要短，避免大对象按值捕获
- **上层 cpp 走容器而不是裸 `char*` / `uint8_t*`** — 容器带长度与边界语义，减少越界/长度丢失；缓冲优先 span/string_view
- **返回值优先用 `std::optional<T>` 而不是一般类型** — 显式表达有无值，杜绝 -1/NULL 等哨兵歧义
- **错误码/status 而非异常** — 与中间件 `MINI_ERR_*` 一致、可检查、不依赖 EH
- **缓冲传参用 span/string_view** — 带长度零拷贝，减少裸指针长度丢失
- **固定表用 array 或 constexpr** — 数据进 Flash、无堆、启动即可用
- **`enum class` 替代宏枚举** — 强类型、作用域清晰、少污染
- **用 `{}` 统一初始化** — 减少未初始化 UB，意图明确
- **ISR 只置位/入队、业务下半部处理** — 对齐 fast_path，避免中断里重活
- **有能力时显式使用移动语义而非拷贝语义** — 移动语义避免不必要拷贝；注意：仅"有能力"时显式使用，不要大量显式用移动语义（对水平要求高，易内存泄漏）

### 少用

- **少用模板元编程** — 编译慢、符号膨胀、难读难调；仅在确有复用收益时使用
- **少用宏定义** — 无类型检查、调试困难、易卫生问题；常量与内联函数优先
- **少用虚函数** — 虚表占 Flash/RAM、难内联；优先静态分派/模板或函数表
- **避免动态 std 容器与 `std::string`** — 堆分配与 Flash 膨胀；改用 `std::array`、C 数组或项目定容类型
- **少用 iostream/locale** — 体积大、嵌入式无意义
- **少用浮点，能定点则定点** — 无 FPU 时慢且代码大
- **少用全局可变状态** — 易竞态；模块内 static + 明确 API
- **少用多重继承/虚继承** — 布局复杂难审、体积与歧义

### 非必要不用

- **非必要不用 `std::function`** — 可能分配；简单回调优先函数指针或短 lambda
- **非必要禁止递归** — MCU 栈小，递归深度不可控易栈溢出；改为迭代或显式栈
- **非必要不用深度拷贝** — 深拷贝耗栈/耗时；优先引用、移动、string_view/span
- **非必要别走巨复杂 cpp 语法** — 可读性差、工具链差异大、体积膨胀；保持简单可审查子集
- **非必要不用 shared_ptr 等堆智能指针** — 仍可能堆；用引用/句柄/对象池
- **非必要不用 std::function** — 易堆/超容量；优先函数指针或短 lambda
- **非必要不做热路径狂打日志** — 抖动；ISR 禁止重活与格式化
- **非必要不用 thread_local 大对象** — BSS/栈压力，生命周期难控

### 禁止（仓规）

- **禁止异常** — 异常表占 Flash，嵌入式常关 EH；统一用 status/错误码
- **禁止 rtti** — `typeid`/`dynamic_cast` 占空间；用静态类型与 variant/枚举
- **禁止应用层 goto** — 破坏结构化控制流；用函数拆分与状态机
- **禁止 `new`/`delete`** — 堆不确定、碎片化；用静态存储、`std::array` 或对象池
- **禁止 `malloc`/`free`/`realloc`** — 同堆问题；全部静态或池化
- **禁止应用层直接调 `hal_*` 或厂商 SDK** — 破坏分层；业务代码建议走 device/VFS/EventBus，需要 OS 能力时直接用内核原生 API（应用层不在中间件强制范围内）
- **禁止 ISR 里 mutex/malloc/打印/重逻辑** — fast_path 红线，易死锁与抖动
- **开启 `DEVICE_WARN_UNUSED_RESULT` 后禁止忽略 `device_*` 返回值** — 该开关默认关闭（应用层可宽松）；开启后忽略 `device_open/read/write/ioctl` 返回值会报警。底层 HAL/bus 的 `MINI_WARN_UNUSED_RESULT` 默认开启始终强制，确需忽略用 `MINI_IGNORE_RESULT()`
- **禁止 C 风格 VLA** — 栈大小运行期不定，易溢出
- **禁止依赖未定义行为** — 未初始化/越界难复现
- **禁止头文件放非 inline 重定义实体** — ODR 与代码膨胀
- **禁止业务直调 `xTaskCreate` 等内核 API** — 统一 `mini_task_*`，便于换 OS 后端
- **禁止散落 magic number** — 走 Kconfig/config.h 或命名常量

---

## 相关文档

- [coding_style.md](coding_style.md) · [service_spec.md](service_spec.md) · [fast_path.md](fast_path.md)
