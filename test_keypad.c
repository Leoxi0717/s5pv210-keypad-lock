/*
 * test_keypad.c —— /dev/keypad 测试程序（6 位密码锁）
 *
 * 用法：./test_keypad [/dev/keypad]
 *   0-9 输入数字（数码管显示刚按的数字）；'*' 清空；'A' 退格；'#' 确认
 *   密码 123456：输对打印 OK! unlock；输错打印 WRONG! locked
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define KEYPAD_IOC_CLEAR  _IO('K', 1)
#define PASS_LEN 6
static const char PASSWORD[PASS_LEN] = {'1', '2', '3', '4', '5', '6'};

int main(int argc, char **argv)
{
    const char *dev = (argc > 1) ? argv[1] : "/dev/keypad";
    int fd, n = 0;
    char input[PASS_LEN];
    char k;

    fd = open(dev, O_RDWR);
    if (fd < 0) {
        perror("open /dev/keypad");
        return 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("keypad test start, dev=%s\n", dev);

    while (1) {
        if (read(fd, &k, 1) != 1)
            continue;
        printf("key=%c  n=%d/%d\n", k, n, PASS_LEN);

        if (k >= '0' && k <= '9') {
            if (n < PASS_LEN) {
                input[n++] = k;
                write(fd, &k, 1);            /* 数码管显示刚按下的数字 */
            }
        } else if (k == '*') {
            n = 0;
            ioctl(fd, KEYPAD_IOC_CLEAR, 0);
            printf("cleared\n");
        } else if (k == 'A') {
            if (n > 0) n--;
            printf("backspace -> n=%d\n", n);
        } else if (k == '#') {
            if (n == PASS_LEN && memcmp(input, PASSWORD, PASS_LEN) == 0)
                printf("OK! unlock\n");
            else
                printf("WRONG! locked\n");
            n = 0;
            ioctl(fd, KEYPAD_IOC_CLEAR, 0);
        }
    }

    close(fd);
    return 0;
}
