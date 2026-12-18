/*
 * password_lock.c —— 6 位密码锁（S3C6410 教学实验箱 · 用户态版）
 *
 * 资源：
 *   - 4x4 矩阵键盘：ScanKey() 来自 4x4key/key.c
 *   - 8 位数码管（74LS164）：numberShow_int() 来自 led7.c
 *   - 蜂鸣器：BELLCTRL（buzzer 例程）
 *   - 串口：printf（bsp_init 已处理）
 *
 * 按键：0-9 输入数字；'*' 清空；'#' 确认；'A' 退格；B/C/D 忽略
 * 密码：123456（改 PASSWORD 即可）
 * 反馈：输对 → 短响两声；输错 → 长响一声；按满 6 位要按 '#' 确认
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "bsp.h"

#define SPI_DELY 120
#define PASS_LEN 6

static const char PASSWORD[PASS_LEN] = {'1', '2', '3', '4', '5', '6'};

/* ---------------- 数码管（led7.c 原样搬过来） ---------------- */
static void numberShow_int(unsigned num)
{
    unsigned char ledbuf[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};
    unsigned char i, temp, k;

    if (num > 9) return;

    /* 8 digits share cascaded 74LS164: send 8x8 bits per round */
    for (k = 0; k < 8; k++)
    {
        for (i = 0; i < 8; i++)
        {
            port_write(LED_SPICLK, 0);
            mmdelay(50);

            temp = (ledbuf[num]) & (0x80 >> i);
            if (0 == temp)
                port_write(LED_SPIMO, 0);
            else
                port_write(LED_SPIMO, 1);

            mmdelay(50);
            port_write(LED_SPICLK, 1);
            mmdelay(SPI_DELY);
        }
    }
}

/* ---------------- 键盘（4x4key/key.c 的 ScanKey） ---------------- */
static unsigned char ScanKey(char *buf)
{
    char keyArr[4][4] = {{'1', '2', '3', 'A'},
                         {'4', '5', '6', 'B'},
                         {'7', '8', '9', 'C'},
                         {'*', '0', '#', 'D'}};

    volatile unsigned char hScan, vScan, vTemp, bNumPressed = 0, i, j;

    port_write(KEYA_R_1, 0);
    port_write(KEYA_R_2, 0);
    port_write(KEYA_R_3, 0);
    port_write(KEYA_R_4, 0);
    mmdelay(1);

    vScan  = port_read(KEYA_D_1) << 4;
    vScan |= port_read(KEYA_D_2) << 5;
    vScan |= port_read(KEYA_D_3) << 6;
    vScan |= port_read(KEYA_D_4) << 7;
    vScan = (~vScan) >> 4;
    mmdelay(1);

    /* 状态切换的空读 */
    port_read(KEYA_R_1); port_read(KEYA_R_1);
    port_read(KEYA_R_2); port_read(KEYA_R_2);
    port_read(KEYA_R_3); port_read(KEYA_R_3);
    port_read(KEYA_R_4); port_read(KEYA_R_4);
    mmdelay(1);

    port_write(KEYA_D_1, 0);
    port_write(KEYA_D_2, 0);
    port_write(KEYA_D_3, 0);
    port_write(KEYA_D_4, 0);
    mmdelay(1);

    hScan  = port_read(KEYA_R_1) << 4;
    hScan |= port_read(KEYA_R_2) << 5;
    hScan |= port_read(KEYA_R_3) << 6;
    hScan |= port_read(KEYA_R_4) << 7;
    hScan = (~hScan) >> 4;
    mmdelay(1);

    for (j = 4; j >= 1; j--)
    {
        vTemp = vScan;
        if ((hScan & (1 << (j - 1))) != 0)
        {
            for (i = 4; i >= 1; i--)
                if ((vTemp & (1 << (i - 1))) != 0)
                {
                    buf[bNumPressed++] = keyArr[j - 1][i - 1];
                    vTemp -= (1 << (i - 1));
                }
            hScan -= (1 << (j - 1));
        }
    }
    return bNumPressed;
}

/* ---------------- 蜂鸣器 ---------------- */
static void beep(int times, int on_ms, int off_ms)
{
    int i;
    for (i = 0; i < times; i++)
    {
        port_write(BELLCTRL, 1);
        mmdelay(on_ms);
        port_write(BELLCTRL, 0);
        if (off_ms > 0) mmdelay(off_ms);
    }
}

/* 等按键松开，避免长按被当成多次输入 */
static void wait_release(void)
{
    char tmp[5];
    while (ScanKey(tmp) > 0)
        mmdelay(30);
}

int main(int argc, char *argv[])
{
    char buf[5];
    char input[PASS_LEN];
    int n = 0;
    unsigned char cnt;
    char key;

    bsp_init();
    printf("password lock start (PASS=%c%c%c%c%c%c)\r\n",
           PASSWORD[0], PASSWORD[1], PASSWORD[2], PASSWORD[3], PASSWORD[4], PASSWORD[5]);
    numberShow_int(0);

    while (1)
    {
        cnt = ScanKey(buf);
        if (cnt > 0)
        {
            key = buf[0];
            wait_release();
            printf("key=%c  n=%d/%d\r\n", key, n, PASS_LEN);

            if (key >= '0' && key <= '9')
            {
                if (n < PASS_LEN)
                {
                    input[n++] = key;
                    numberShow_int(key - '0');   /* 数码管显示刚按下的数字 */
                }
                else
                {
                    printf("input full, press '#' to confirm or '*' to clear\r\n");
                }
            }
            else if (key == '*')
            {
                n = 0;
                numberShow_int(0);
                printf("cleared\r\n");
            }
            else if (key == 'A')
            {
                if (n > 0) n--;
                numberShow_int(n);
                printf("backspace -> n=%d\r\n", n);
            }
            else if (key == '#')
            {
                if (n == PASS_LEN && strncmp(input, PASSWORD, PASS_LEN) == 0)
                {
                    printf("OK! unlock\r\n");
                    beep(2, 120, 120);          /* 短响两声 */
                }
                else
                {
                    printf("WRONG! locked\r\n");
                    beep(1, 800, 0);            /* 长响一声 */
                }
                n = 0;
                numberShow_int(0);
            }
        }
        mmdelay(40);
    }

    close_port_device();
    return 0;
}

/* end of file */
