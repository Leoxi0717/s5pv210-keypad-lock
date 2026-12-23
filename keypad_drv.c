/*
 * keypad_drv.c —— S5PV210 (MINI210) 4x4 矩阵键盘 + 8 位数码管 字符设备驱动
 *
 * 硬件（与 lab3_real/key4x4.c 一致）：
 *   行 KEYA_R_1~4 : GPH3 位 0~3  (输出)
 *   列 KEYA_D_1~4 : GPH2 位 0~3  (输入，上拉)
 *   数码管 CLK/DATA : GPH2 位 4/5 (输出，74LS164 级联)
 *   GPIO 基址 0xE0200000
 *
 * 用户接口 /dev/keypad：
 *   read()  : 阻塞等待一个按键，返回 1 字节 ASCII（'1'..'9','0','*','#','A'..'D'）
 *             非阻塞(O_NONBLOCK) 无键时返回 -EAGAIN
 *   write() : 把字符串里的数字显示到 8 位数码管（右对齐，最多 8 位；非数字显示空白）
 *   ioctl(KEYPAD_IOC_CLEAR) : 清空数码管
 *
 * 扫描：10ms 定时器轮询，连续 3 次一致才认为稳定（约 30ms 消抖），
 *       松开后(last_key 归 0)才允许下一次触发。
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/uaccess.h>
#include <linux/timer.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/spinlock.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/ioctl.h>
#include <linux/kdev_t.h>

#define GPIO_BASE_PHYS   0xE0200000UL
#define GPIO_MAP_SIZE    0x1000

#define GPH2CON_OFF 0x0C40
#define GPH2DAT_OFF 0x0C44
#define GPH2PUD_OFF 0x0C48
#define GPH3CON_OFF 0x0C60
#define GPH3DAT_OFF 0x0C64
#define GPH3PUD_OFF 0x0C68

#define BIT_CLK   4
#define BIT_DATA  5

#define KEYPAD_IOC_CLEAR  _IO('K', 1)

static void __iomem *gpio_base;
static void __iomem *gph2con, *gph2dat, *gph2pud;
static void __iomem *gph3con, *gph3dat, *gph3pud;

static const unsigned char ledbuf[10] = {
    0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f
};

static const char keymap[4][4] = {
    {'1', '2', '3', 'A'},
    {'4', '5', '6', 'B'},
    {'7', '8', '9', 'C'},
    {'*', '0', '#', 'D'}
};

/* ---------------- 设备 ---------------- */
static dev_t dev_id;
static struct cdev keypad_cdev;
static struct class *keypad_class;
static struct device *keypad_dev;

/* ---------------- 按键环形缓冲 ---------------- */
#define RING_SIZE 16
static char ring_buf[RING_SIZE];
static int ring_r, ring_w, ring_cnt;
static DEFINE_SPINLOCK(keypad_lock);
static DECLARE_WAIT_QUEUE_HEAD(key_wq);

/* ---------------- 数码管显示缓存（-1 = 空白） ---------------- */
static int disp[8] = {0, 0, 0, 0, 0, 0, 0, 0};

/* ---------------- 扫描状态 ---------------- */
static struct timer_list scan_timer;
static char cand_key;
static int  cand_cnt;
static char last_key;

/* 调用者必须已持有 keypad_lock */
static void keypad_show_locked(void)
{
    int k, i;
    unsigned char code;
    u32 v;

    for (k = 8; k > 0; k--) {
        code = (disp[k - 1] >= 0) ? ledbuf[disp[k - 1]] : 0x00;
        for (i = 0; i < 8; i++) {
            v = readl(gph2dat);
            v &= ~(1 << BIT_CLK);
            writel(v, gph2dat);

            v = readl(gph2dat);
            if (code & (0x80 >> i))
                v |= (1 << BIT_DATA);
            else
                v &= ~(1 << BIT_DATA);
            writel(v, gph2dat);

            v = readl(gph2dat);
            v |= (1 << BIT_CLK);
            writel(v, gph2dat);
            udelay(2);
        }
    }
}

/* 调用者必须已持有 keypad_lock */
static char keypad_scan_locked(void)
{
    int r, c;
    u32 rowbits, v;

    for (r = 0; r < 4; r++) {
        rowbits = 0x0f & ~(1 << r);
        v = readl(gph3dat);
        writel((v & ~0x0f) | rowbits, gph3dat);
        udelay(60);

        for (c = 0; c < 4; c++) {
            if (((readl(gph2dat) >> c) & 1) == 0) {
                v = readl(gph3dat);
                writel(v | 0x0f, gph3dat);
                return keymap[r][c];
            }
        }
    }
    v = readl(gph3dat);
    writel(v | 0x0f, gph3dat);
    return 0;
}

static void keypad_timer_func(unsigned long data)
{
    char k;
    unsigned long flags;
    int new_event = 0;

    spin_lock_irqsave(&keypad_lock, flags);
    k = keypad_scan_locked();

    if (k == cand_key) {
        if (cand_cnt < 10)
            cand_cnt++;
    } else {
        cand_key = k;
        cand_cnt = 0;
    }

    if (cand_key) {
        /* 连续 3 次一致（≈30ms）且和上次按下的键不同 → 上报一次 */
        if (cand_cnt >= 3 && cand_key != last_key) {
            last_key = cand_key;
            ring_buf[ring_w] = cand_key;
            ring_w = (ring_w + 1) % RING_SIZE;
            if (ring_cnt < RING_SIZE)
                ring_cnt++;
            new_event = 1;
        }
    } else if (cand_cnt >= 8) {
        /* 松手确认：连续 8 次(≈80ms)无键才允许下次触发，滤掉触点抖动 */
        last_key = 0;
    }
    spin_unlock_irqrestore(&keypad_lock, flags);

    if (new_event)
        wake_up_interruptible(&key_wq);

    mod_timer(&scan_timer, jiffies + msecs_to_jiffies(10));
}

static ssize_t keypad_read(struct file *filp, char __user *ubuf,
                           size_t count, loff_t *ppos)
{
    char k;
    unsigned long flags;
    int ret;

    if (count == 0)
        return 0;

    if (filp->f_flags & O_NONBLOCK) {
        spin_lock_irqsave(&keypad_lock, flags);
        if (ring_cnt == 0) {
            spin_unlock_irqrestore(&keypad_lock, flags);
            return -EAGAIN;
        }
        k = ring_buf[ring_r];
        ring_r = (ring_r + 1) % RING_SIZE;
        ring_cnt--;
        spin_unlock_irqrestore(&keypad_lock, flags);
        if (copy_to_user(ubuf, &k, 1))
            return -EFAULT;
        return 1;
    }

    /*
     * wait_event 的唤醒与取数据之间没有锁，可能被另一个读者抢先取空；
     * 所以拿到锁后必须再检查一次 ring_cnt，空了就回去继续等。
     */
    for (;;) {
        ret = wait_event_interruptible(key_wq, ring_cnt > 0);
        if (ret)
            return -ERESTARTSYS;

        spin_lock_irqsave(&keypad_lock, flags);
        if (ring_cnt > 0) {
            k = ring_buf[ring_r];
            ring_r = (ring_r + 1) % RING_SIZE;
            ring_cnt--;
            spin_unlock_irqrestore(&keypad_lock, flags);
            break;
        }
        spin_unlock_irqrestore(&keypad_lock, flags);
    }

    if (copy_to_user(ubuf, &k, 1))
        return -EFAULT;
    return 1;
}

static ssize_t keypad_write(struct file *filp, const char __user *ubuf,
                            size_t count, loff_t *ppos)
{
    char tmp[8];
    int i, len;
    unsigned long flags;

    len = count > 8 ? 8 : (int)count;
    if (len > 0) {
        if (copy_from_user(tmp, ubuf, len))
            return -EFAULT;
    }

    spin_lock_irqsave(&keypad_lock, flags);
    for (i = 0; i < 8; i++)
        disp[i] = -1;
    for (i = 0; i < len; i++) {
        char c = tmp[len - 1 - i];          /* 右对齐 */
        disp[7 - i] = (c >= '0' && c <= '9') ? (c - '0') : -1;
    }
    keypad_show_locked();
    spin_unlock_irqrestore(&keypad_lock, flags);

    return count;
}

static long keypad_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
    unsigned long flags;
    int i;

    if (cmd == KEYPAD_IOC_CLEAR) {
        spin_lock_irqsave(&keypad_lock, flags);
        for (i = 0; i < 8; i++)
            disp[i] = -1;
        keypad_show_locked();
        spin_unlock_irqrestore(&keypad_lock, flags);
        return 0;
    }
    return -EINVAL;
}

static int keypad_open(struct inode *inode, struct file *filp)
{
    return 0;
}

static int keypad_release(struct inode *inode, struct file *filp)
{
    return 0;
}

static const struct file_operations keypad_fops = {
    .owner          = THIS_MODULE,
    .open           = keypad_open,
    .release        = keypad_release,
    .read           = keypad_read,
    .write          = keypad_write,
    .unlocked_ioctl = keypad_ioctl,
};

static void keypad_gpio_init(void)
{
    u32 v;

    writel(0x00001111, gph3con);        /* GPH3[0:3] 输出（行） */
    writel(0x00000000, gph3pud);        /* 行无上下拉 */
    writel(0x00110000, gph2con);        /* GPH2[0:3] 输入，GPH2[4:5] 输出（CLK/DATA） */
    writel(0x000000aa, gph2pud);        /* GPH2[0:3] 上拉 */

    v = readl(gph3dat);
    writel(v | 0x0f, gph3dat);          /* 行线空闲为高 */
}

static int __init keypad_init(void)
{
    int ret, i;
    unsigned long flags;

    gpio_base = ioremap(GPIO_BASE_PHYS, GPIO_MAP_SIZE);
    if (!gpio_base)
        return -ENOMEM;

    gph2con = gpio_base + GPH2CON_OFF;
    gph2dat = gpio_base + GPH2DAT_OFF;
    gph2pud = gpio_base + GPH2PUD_OFF;
    gph3con = gpio_base + GPH3CON_OFF;
    gph3dat = gpio_base + GPH3DAT_OFF;
    gph3pud = gpio_base + GPH3PUD_OFF;

    keypad_gpio_init();

    /* 初始显示 0 */
    spin_lock_irqsave(&keypad_lock, flags);
    for (i = 0; i < 8; i++)
        disp[i] = 0;
    keypad_show_locked();
    spin_unlock_irqrestore(&keypad_lock, flags);

    ret = alloc_chrdev_region(&dev_id, 0, 1, "keypad");
    if (ret) {
        pr_err("keypad: alloc_chrdev_region failed (%d)\n", ret);
        goto err_unmap;
    }

    cdev_init(&keypad_cdev, &keypad_fops);
    keypad_cdev.owner = THIS_MODULE;
    ret = cdev_add(&keypad_cdev, dev_id, 1);
    if (ret) {
        pr_err("keypad: cdev_add failed (%d)\n", ret);
        goto err_region;
    }

    keypad_class = class_create(THIS_MODULE, "keypad");
    if (IS_ERR(keypad_class)) {
        ret = PTR_ERR(keypad_class);
        goto err_cdev;
    }

    keypad_dev = device_create(keypad_class, NULL, dev_id, NULL, "keypad");
    if (IS_ERR(keypad_dev)) {
        ret = PTR_ERR(keypad_dev);
        goto err_class;
    }

    setup_timer(&scan_timer, keypad_timer_func, 0);
    mod_timer(&scan_timer, jiffies + msecs_to_jiffies(10));

    pr_info("keypad: loaded, major=%d minor=%d, /dev/keypad ready\n",
            MAJOR(dev_id), MINOR(dev_id));
    return 0;

err_class:
    class_destroy(keypad_class);
err_cdev:
    cdev_del(&keypad_cdev);
err_region:
    unregister_chrdev_region(dev_id, 1);
err_unmap:
    iounmap(gpio_base);
    return ret;
}

static void __exit keypad_exit(void)
{
    del_timer_sync(&scan_timer);
    device_destroy(keypad_class, dev_id);
    class_destroy(keypad_class);
    cdev_del(&keypad_cdev);
    unregister_chrdev_region(dev_id, 1);
    iounmap(gpio_base);
    pr_info("keypad: unloaded\n");
}

module_init(keypad_init);
module_exit(keypad_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("lab");
MODULE_DESCRIPTION("S5PV210 4x4 keypad + 7-seg LED char device driver");
