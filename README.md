# S5PV210 矩阵键盘密码锁（Linux 字符设备驱动）

基于 **FriendlyARM MINI210（S5PV210，Cortex-A8）+ Linux 3.0.8-FriendlyARM** 的嵌入式 Linux 小项目：
内核字符设备驱动负责 4x4 矩阵键盘扫描与 8 位数码管显示，用户态程序实现一个 6 位密码锁。

## 功能

- `/dev/keypad` 字符设备驱动
  - `read()`：阻塞等待按键，返回 1 字节 ASCII（`0-9 * # A-D`）；`O_NONBLOCK` 无键返回 `-EAGAIN`
  - `write()`：把字符串里的数字显示到 8 位数码管（右对齐，最多 8 位）
  - `ioctl(KEYPAD_IOC_CLEAR)`：清空数码管
- `test_keypad`：密码锁应用（密码 `123456`，`*` 清空，`A` 退格，`#` 确认）

## 硬件连接

| 功能 | 引脚 | 说明 |
|---|---|---|
| 矩阵键盘 行（4 条） | GPH3[0:3] | 输出，空闲为高 |
| 矩阵键盘 列（4 条） | GPH2[0:3] | 输入，内部上拉 |
| 数码管 CLK / DATA | GPH2[4] / GPH2[5] | 输出，74LS164 级联 8 位共阴数码管 |

GPIO 物理基址 `0xE0200000`（GPH2CON 偏移 `0x0C40`，GPH3CON 偏移 `0x0C60`）。

## 架构

```
        用户态                                    内核态
 ┌──────────────────┐   read()/write()/ioctl()  ┌────────────────────┐
 │   test_keypad    │ ────────────────────────▶ │  /dev/keypad       │
 │  (密码锁逻辑)     │ ◀──────────────────────── │  keypad_drv.ko     │
 └──────────────────┘                           │  ├─ read/write/ioctl│
                                                │  ├─ ring_buf(16B)  │
                                                │  ├─ 等待队列 key_wq │
                                                │  ├─ 10ms 定时器扫描 │
                                                │  └─ ioremap GPIO   │
                                                └─────────┬──────────┘
                                                          │ readl/writel
                                                ┌─────────▼──────────┐
                                                │  GPH2 / GPH3 寄存器 │
                                                └────────────────────┘
```

## 驱动要点

- **扫描**：10ms 定时器轮询，逐行拉低读列线（单行拉低，无鬼键）
- **消抖**：连续 3 次扫描结果一致（≈30ms）才认为稳定；松开同样连续 3 次确认后才允许下一次触发
- **阻塞读**：`wait_event_interruptible()` 睡眠，定时器发现按键后 `wake_up_interruptible()` 唤醒
- **并发保护**：`spin_lock_irqsave()` 保护环形缓冲与寄存器访问
- **设备节点**：`alloc_chrdev_region` + `cdev_add` + `class_create` + `device_create`，动态主设备号

## 编译

依赖：内核源码（已用 `mini210_linux_defconfig` 全编过，产生 `Module.symvers`）、交叉编译器 `arm-linux-gcc 4.5.1`。

```sh
# 内核（若还没编过）
export ARCH=arm CROSS_COMPILE=arm-linux-
make mini210_linux_defconfig
make zImage -j2

# 驱动模块 + 测试程序
cd keypad_drv
make            # 生成 keypad_drv.ko
make app        # 生成 test_keypad（静态链接）
```

模块 vermagic：`3.0.8-FriendlyARM preempt mod_unload ARMv7`

## 运行（板子上，root）

```sh
insmod keypad_drv.ko
dmesg | tail -5                 # keypad: loaded, major=NNN minor=0, /dev/keypad ready
ls -l /dev/keypad               # 没有就手动建：mknod /dev/keypad c <major> 0
./test_keypad
rmmod keypad_drv
```

## 目录

```
keypad_drv.c    内核字符设备驱动（376 行）
test_keypad.c   用户态密码锁测试程序
Makefile        模块 + 应用编译
password_lock.c 早期用户态版本（/dev/mem 直接操作寄存器，未用内核驱动）
README.md
```

## 踩过的坑

- 板子是 S5PV210/MINI210，不是 S3C6410（旧 bsp.h 注释是抄来的）
- 板子内核是 `3.0.8-FriendlyARM`：内核源码要用对应 3.0.8 版本、`mini210_linux_defconfig` 全编 zImage，
  否则模块 vermagic 对不上 `insmod` 会失败
- 编译内核需要 `bc`（生成 `kernel/timeconst.h`）
- 模块主设备号是动态分配的，每次 `insmod` 可能不同；用 `device_create` 让 mdev/udev 自动建节点，或看 `dmesg` 后 `mknod`
