# GS32Scope 串口驱动移植

该目录是编译进目标板固件的 C 驱动。Windows 上位机通过「选项 → 采集设置 → 调试器 → SERIAL」使用它。

## 把驱动加入工程

1. 将 `GS32Scope` 目录复制到 GS32 Studio 工程中，把 `GS32Scope.c` 加入编译，并将该目录加入头文件搜索路径。
2. 初始化目标板的 UART。上位机和板端使用同一个波特率，帧格式为 8 数据位、无校验、1 停止位。使用 USB 转串口时按板卡定义接好 RX、TX 和地。
3. 调用 `GS32Scope_init`，提供允许访问的变量或 RAM 区间。区域表需要在采集期间一直有效。将需要写入的区域标为可写，其他区域保持只读。驱动信息区由驱动自己提供。
4. 将 UART 收到的每个字节传给 `GS32Scope_receiveByte`，实现发送回调 `GS32Scope_send`。回调返回前需发送完或把数据复制到自己的发送缓冲区。UART 出错或确认帧中途超时后，可调用 `GS32Scope_resetReceiver`。

### GS32F00137H 的 SCIA 接入示例

以下代码使用 GS32 Studio SDK。该例程的 SCIA 使用 GPIO29 发送、GPIO28 接收。使用其他板卡时按实际布线修改。

```c
#include "device.h"
#include "driverlib.h"
#include "GS32Scope.h"

extern volatile float sinx;

static const GS32Scope_Region scopeRegions[] = {
    { &sinx, sizeof(sinx), false },
};

void GS32Scope_send(const uint8_t *data, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        UART_writeCharBlockingNonFIFO(SCIA_BASE, data[i]);
}

/* 在 Device_init() 之后调用。 */
void scopeSerialInit(void)
{
    UartPrint_init(SCIA_BASE, 115200);
    GS32Scope_init(scopeRegions, sizeof(scopeRegions) / sizeof(scopeRegions[0]));
}

/* 在主循环中反复调用，也可从 UART 接收队列逐字节交给驱动。 */
void scopeSerialPoll(void)
{
    while (SCI_isDataAvailableNonFIFO(SCIA_BASE))
        GS32Scope_receiveByte((uint8_t)SCI_readCharNonBlocking(SCIA_BASE));
}
```

连续波形的计算可以留在定时器中断中。使用串口中断时，可让中断只接收字节，由主循环或任务处理协议和发送，避免发送阻塞中断。尽量使用专门的 UART，采集时保持该端口没有调试打印。

## 在上位机连接

1. 编译并烧录，保留此次编译生成的 ELF。工程需包含调试符号，且保留 `____serialDriverSettings` 符号。
2. 打开 GS32Scope 的采集设置，选择此 ELF。将调试器改为 `SERIAL`，扫描并选择 COM 口，设定波特率。
3. 点击「检测驱动」。检测通过后会显示板端协议版本和同次采样允许的变量数。默认固件最多支持 10 个采样变量，可在板端编译选项中定义 `GS32SCOPE_MAX_VARIABLES` 后重新构建。
4. 导入 ELF 变量，拖到曲线或表格，开始采样。需要读整组数组时，在 XY 图中启用「数组显示」。要从表格写入变量，变量属性和板端区域都需允许写入。

如果检测超时，先确认 COM 口没有被串口助手占用，波特率与板端一致，已烧入带驱动的固件。变量能从 ELF 导入但读不到时，检查板端区域是否覆盖该变量。实际采样率取决于波特率、变量数和 USB 转串口延迟。安装了 FTDI D2XX 驱动时，上位机会为匹配的 FTDI 串口在本次连接期间启用低延迟模式。
