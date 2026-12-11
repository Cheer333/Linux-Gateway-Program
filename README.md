# IoT Bridge — Modbus TCP ↔ OneNet 云边协同网关

运行于 Linux 的桥接程序，作为本地 Modbus TCP 从站设备与 OneNet 云平台之间的双向数据通道，实现温度、湿度、继电器、电机转速四项状态的采集上云与云端远程控制。

## 功能

- **本地 → 云端**：周期性读取 Modbus 从站（modism）的温度、湿度、继电器、电机转速寄存器，通过 MQTT 上报至 OneNet，云端属性页面实时反映本地设备的真实状态。
- **云端 → 本地**：OneNet 下发继电器 / 电机转速控制指令后，程序解析指令并写入 Modbus 从站寄存器，本地设备状态随之改变。
- **双向状态一致**：无论状态变化发生在本地（modism 被直接操作）还是云端（OneNet 下发指令），另一侧都会同步更新，不存在"各管各的"的状态割裂问题。
- **快速同步**：云端下发指令写入本地成功后，不必等待固定周期，约 200ms 内即可完成一次补报，云端页面能较快看到生效后的新值。
- **网络异常自愈**：Modbus TCP 连接出现超时、断连、重置等异常时自动检测并重连，无需人工干预。

## 架构

程序启动后创建两个线程，通过共享状态结构体（互斥锁 + 条件变量保护）协作：

```
┌─────────────────┐        共享状态 shared_data_t        ┌──────────────────┐
│  MQTT 线程        │  <--- mutex/cond 保护的共享状态 ---> │  Modbus 线程        │
│  mqtt_thread_func │                                     │  modbus_thread_func │
└────────┬─────────┘                                     └─────────┬────────┘
         │                                                          │
         │ 周期/即时上报 (thing/property/post)                       │ 周期读取 4 个寄存器
         │ 订阅云端下发 (thing/property/set)                         │ 收到写请求后执行写入
         ▼                                                          ▼
    OneNet 云平台                                          Modbus TCP 从站（modism）
```

- **MQTT 线程**：负责与 OneNet 的连接、周期性属性上报、订阅 `thing/property/set` 并解析云端下发的控制指令，回复 `thing/property/set_reply`。
- **Modbus 线程**：负责与本地 Modbus TCP 从站的读写。空闲时周期性读取四个寄存器同步到共享状态；收到云端写请求时（由 MQTT 线程通过条件变量唤醒）执行对应的寄存器写入。

两个线程之间不直接调用彼此的函数，只通过共享的 `shared_data_t` 结构体和条件变量通信，避免了 MQTT 网络 I/O 和 Modbus TCP 网络 I/O 相互阻塞。

## 寄存器与属性映射

Modbus 寄存器地址与 OneNet 物模型属性名的对应关系：

| 寄存器地址 | 含义 | 读写权限 | OneNet 属性名 | 说明 |
|---|---|---|---|---|
| 0x0000 | 温度 | 只读 | `temperature` | 寄存器值为实际温度 x10 的整数 |
| 0x0001 | 湿度 | 只读 | `wet` | 寄存器值为实际湿度 x10 的整数 |
| 0x0002 | 继电器 | 可读可写 | `open` | 0=关闭，1=开启 |
| 0x0003 | 电机转速 | 可读可写 | `speed` | 有符号 16 位，范围 -100~100 |

属性名需与 OneNet 后台物模型定义完全一致，否则平台无法识别上报字段或解析下发指令。

## 文件说明

| 文件 | 作用 |
|---|---|
| `main.c` | 程序入口，OneNet/MQTT 配置，MQTT 线程与 Modbus 线程的实现 |
| `modbusmaster.c` / `modbusmaster.h` | Modbus TCP 主站封装：连接管理、自动重连、四个寄存器的读写接口 |
| `shared.c` / `shared.h` | 线程间共享状态结构体的定义与初始化 |

## 编译

依赖库：
- [Paho MQTT C Client](https://github.com/eclipse/paho.mqtt.c)（`libpaho-mqtt3c`）
- [cJSON](https://github.com/DaveGamble/cJSON)
- [libmodbus](https://libmodbus.org/)
- POSIX Threads（系统自带）

```bash
gcc main.c shared.c modbusmaster.c -o iot_bridge \
    -lpaho-mqtt3c -lcjson -lmodbus -lpthread
```

如果库或头文件不在标准路径下，需要额外加 `-I`（头文件路径）和 `-L`（库文件路径）。

## 运行前需要修改的配置

**`modbusmaster.c`** 顶部：

```c
#define MODBUS_SERVER_IP "10.228.255.52"   // 改成实际的 modism 设备 IP
#define MODBUS_PORT      502
#define MODBUS_SLAVE_ID  1
```

**`main.c`** 顶部的 OneNet 接入参数（产品 ID、设备名、鉴权 Token）需要对应到你自己在 OneNet 平台注册的产品和设备：

```c
#define ONENET_SERVER    "tcp://183.230.102.116:1883"
#define ONENET_CLIENTID  "你的设备名"
#define ONENET_USERNAME  "你的产品ID"
#define ONENET_PASSWORD  "从OneNet平台生成的鉴权token"
```

Token 有过期时间（对应 URL 参数里的 `et` 字段），过期后需要在 OneNet 平台重新生成。

## 运行

```bash
./iot_bridge
```

正常运行时会在终端打印：
- 连接 OneNet 成功、订阅主题成功的提示
- 每次向 OneNet 上报四个属性值的日志
- 每次从 modism 读取四个寄存器的日志
- 收到云端下发指令、执行 Modbus 写入成功/失败的日志

按 `Ctrl+C`（`SIGINT`）可以正常退出，程序会等待两个线程结束、清理 Modbus 连接和互斥锁/条件变量资源后再退出。

## 已知限制

- 上报周期固定为 `REPORT_INTERVAL`（默认 5 秒），仅在云端下发写入成功后才会提前触发一次补报，日常的温湿度变化仍按固定周期上报，不做"数值变化才上报"的判断。
- Modbus 写入是异步执行的：云端下发指令后，`set_reply` 确认消息会很快返回，但这只表示"已收到指令"，不代表本地写入已完成；真正的写入结果需要等下一次上报（或触发的补报）才能在 OneNet 属性页面上看到。
