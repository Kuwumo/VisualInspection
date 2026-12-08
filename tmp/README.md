# C++17 变量模型

项目使用 `variables` 命名空间。将 `Variable.hpp` 和 `Variable.cpp` 一起加入项目，调用方包含 `Variable.hpp` 即可。保留编译器默认启用的 RTTI，以便使用 `dynamic_cast`。

- `VariableBase` 统一访问 ID、名称、载荷字节长度、大类和具体类型。可用引用观察已有变量，也可以通过 `std::unique_ptr<VariableBase>` 管理生命周期。基类带虚析构函数。
- `BasicVariable<T>` 直接通过 `value` 读写数据。具体类型由模板参数推导，支持固定宽度的有符号和无符号整数、`float`、`double`、`bool` 和 `std::string`。
- `ComplexVariable` 通过 `bytes` 读写载荷，支持 `Array`、`Struct`、`Enum` 和 `Custom`。传入其他类型会抛出 `std::invalid_argument`。调用方负责复杂载荷的内部编码。
- `byte_length()` 随值实时计算，仅计入载荷。`bool` 占 1 字节，字符串长度按字节计，内嵌的零字节也计入长度。

## 使用示例

将以下代码保存为 `example.cpp`，与两份源文件放在同一目录。

```cpp
#include "Variable.hpp"

#include <iostream>
#include <memory>
#include <vector>

int main() {
    using namespace variables;

    BasicVariable<std::int32_t> temperature{1001, "Temperature", 25};
    temperature.value = 26;

    std::vector<std::unique_ptr<VariableBase>> values;
    values.push_back(std::make_unique<BasicVariable<std::int32_t>>(temperature));
    values.push_back(std::make_unique<BasicVariable<std::string>>(
        1002, "SensorName", "sensor-A"));
    values.push_back(std::make_unique<ComplexVariable>(
        1003, "Samples", VariableType::Array, ComplexVariable::Bytes{10, 20, 30}));

    for (const auto& entry : values) {
        const VariableBase& variable = *entry;
        std::cout << variable.id() << ' ' << variable.name() << ' '
                  << variable.byte_length() << " bytes\n";

        // A pointer cast returns nullptr if the requested type does not match.
        if (const auto* number = dynamic_cast<const BasicVariable<std::int32_t>*>(&variable)) {
            std::cout << "  value = " << number->value << '\n';
        }
        if (const auto* complex = dynamic_cast<const ComplexVariable*>(&variable)) {
            std::cout << "  first byte = " << unsigned(complex->bytes.at(0)) << '\n';
        }
    }
}
```

在 Visual Studio Developer Command Prompt 中编译并运行。

```bat
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /Fe:example.exe example.cpp Variable.cpp
example.exe
```

在 GCC 或 Clang 下，将 `g++` 换成实际使用的编译器即可。

```sh
g++ -std=c++17 -Wall -Wextra -Wpedantic example.cpp Variable.cpp -o example
./example
```

## 二进制格式设计

源文件提供变量模型。可在其上实现独立的读写函数，采用以下 v1 文件格式。所有多字节整数使用小端序，字段按表中顺序逐个读写。

| 位置 | 字段与编码 |
| --- | --- |
| 文件头 | 4 字节 ASCII 魔数 `VARS`，`uint16` 版本号（`1`），`uint32` 记录数 |
| 记录头 | `uint64` ID，`uint16` 大类，`uint16` 具体类型，`uint32` 名称字节数，`uint64` 载荷字节数 |
| 记录体 | 指定长度的名称字节，紧跟指定长度的载荷字节 |

- **名称和字符串**使用 UTF-8，不附加 `\0` 结束符。内存中的 `std::string` 保存调用方提供的字节，编码和验证可在读写层完成。写入 `string.data()` 指向的内容，以 `string.size()` 为长度。长度超出字段或格式限制时应报错。
- **整数、浮点数和布尔值**使用固定宽度编码。有符号整数采用二进制补码。浮点数先转换成相同宽度的 IEEE 754 无符号位模式，再逐字节写成小端序。C++17 可用 `std::memcpy` 在单个浮点标量和同宽无符号整数之间复制位模式。布尔值用单字节 `0` 或 `1`，读取时拒绝其他值。
- **复杂载荷**逐字节写入 `bytes`。数组可约定元素类型、元素数和元素编码。结构体可约定字段顺序或字段编号。复杂载荷如果独立演进，可在载荷内加入版本号。示例中的三个字节仅用于演示存储和访问。
- **读取校验**先检查魔数、版本和记录数，再检查类别与类型是否匹配、定宽载荷长度是否正确，以及名称和载荷长度是否在配置上限及剩余数据范围内。检查长度后再转换为 `std::size_t`、分配内存或读取。拒绝截断的记录及未知类别或类型。成功读完一条记录后，再构造对应的变量对象。
- **格式演进**保留已经分配的枚举值。编码规则发生不兼容变化时提升版本号。禁止把整个结构体、`std::string` 或 `std::vector` 对象的内存直接写入文件。逐字段编码可避开对象中的指针、填充和编译器布局差异。
