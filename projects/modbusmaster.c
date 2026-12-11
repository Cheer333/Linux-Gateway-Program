#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <modbus.h>
#include "modbusmaster.h"

#define MODBUS_SERVER_IP "10.228.255.52"   // 请修改为实际 IP
#define MODBUS_PORT      502
#define MODBUS_SLAVE_ID  1

#define TEMP_REG_ADDR    0     /* 温度，只读 */
#define WET_REG_ADDR     1     /* 湿度，只读 */
#define OPEN_REG_ADDR    2     /* 继电器，可读可写 */
#define SPEED_REG_ADDR   3     /* 电机转速，可读可写，有符号 */

#define TEMP_SCALE       10.0  // 温度缩放因子
#define WET_SCALE        10.0  // 湿度缩放因子

static modbus_t *ctx = NULL;
static pthread_mutex_t modbus_lock = PTHREAD_MUTEX_INITIALIZER;

// 内部函数：尝试重新连接（调用前必须持有锁）
static int modbus_reconnect(void) {
    if (ctx) {  // 关闭旧连接
        modbus_close(ctx);
        modbus_free(ctx);
        ctx = NULL;
    }
    ctx = modbus_new_tcp(MODBUS_SERVER_IP, MODBUS_PORT);  // 创建新的

    if (ctx == NULL) {
        return -1;
    }
    modbus_set_slave(ctx, MODBUS_SLAVE_ID);
    if (modbus_connect(ctx) == -1) {
        modbus_free(ctx);
        ctx = NULL;
        return -1;
    }
    modbus_set_response_timeout(ctx, 0, 1000000); // 1秒
    printf("Modbus: 重新连接成功\n");
    return 0;
}

int modbus_init(void) {
    pthread_mutex_lock(&modbus_lock);
    int ret = modbus_reconnect();  // 初始化时尝试连接
    pthread_mutex_unlock(&modbus_lock);
    if (ret == 0) {
        printf("Modbus: 连接成功\n");
    } else {
        fprintf(stderr, "Modbus: 初始化连接失败，将在后续操作中重试\n");
    }
    return ret;  // 返回成功或失败，但程序继续运行
}

/* ---- 温度：只读，寄存器0x0000，x10缩放 ---- */
double modbus_read_temperature(void) {
    uint16_t value;
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1.0;
    }

    int rc = modbus_read_registers(ctx, TEMP_REG_ADDR, 1, &value);
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1.0;
    }

    pthread_mutex_unlock(&modbus_lock);
    return (double)value / TEMP_SCALE;
}

/* ---- 湿度：只读，寄存器0x0001，x10缩放 ---- */
int modbus_read_wet(void) {
    uint16_t value;
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    int rc = modbus_read_registers(ctx, WET_REG_ADDR, 1, &value);
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    pthread_mutex_unlock(&modbus_lock);
    /* 返回原始x10整数，main.c里再/10.0存入shared.wet */
    return (int)value;
}

/* ---- 继电器：可读可写，寄存器0x0002，0/1 ---- */
int modbus_read_open(void) {
    uint16_t value;
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    int rc = modbus_read_registers(ctx, OPEN_REG_ADDR, 1, &value);
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    pthread_mutex_unlock(&modbus_lock);
    return (int)value;
}

int modbus_write_open(int value) {
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    int rc = modbus_write_register(ctx, OPEN_REG_ADDR, (uint16_t)(value & 0x01));
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    pthread_mutex_unlock(&modbus_lock);
    return 0;
}

/* ---- 电机转速：可读可写，寄存器0x0003，有符号 -100~100 ----
 * 合法范围含负数，与"负数即失败"的一般约定冲突，
 * 因此失败时返回越界哨兵值 -1000 */
int modbus_read_speed(void) {
    uint16_t value;
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1000;
    }

    int rc = modbus_read_registers(ctx, SPEED_REG_ADDR, 1, &value);
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1000;
    }

    pthread_mutex_unlock(&modbus_lock);
    /* 寄存器是有符号16位存的转速，转int16_t再转int，避免
     * 65436这种"看起来很大"的错误值 */
    return (int)(int16_t)value;
}

int modbus_write_speed(int value) {
    pthread_mutex_lock(&modbus_lock);

    if (!ctx && modbus_reconnect() != 0) {
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    if (value > 100) value = 100;
    if (value < -100) value = -100;

    int rc = modbus_write_register(ctx, SPEED_REG_ADDR, (uint16_t)(int16_t)value);
    if (rc == -1) {
        if (errno == ECONNRESET || errno == ETIMEDOUT || errno == ENOTCONN || errno == EPIPE) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = NULL;
        }
        pthread_mutex_unlock(&modbus_lock);
        return -1;
    }

    pthread_mutex_unlock(&modbus_lock);
    return 0;
}

void modbus_cleanup(void) {
    pthread_mutex_lock(&modbus_lock);
    if (ctx) {
        modbus_close(ctx);
        modbus_free(ctx);
        ctx = NULL;
    }
    pthread_mutex_unlock(&modbus_lock);
}