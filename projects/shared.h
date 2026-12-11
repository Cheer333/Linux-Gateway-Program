#ifndef SHARED_H
#define SHARED_H
#include <pthread.h>

/*
 * 共享数据结构。
 * 字段命名对齐 OneNet 物模型属性名（与项目一 esp8266.ino 保持一致）：
 *   temperature -> 温度（只读，modism采集）
 *   wet         -> 湿度（只读，modism采集）
 *   open        -> 继电器（可读可写，0/1）
 *   speed       -> 电机转速（可读可写，-100~100）
 */
typedef struct {
    /* ---- 当前缓存值（Modbus读回，MQTT上报用） ---- */
    double temperature;     // 当前温度
    double wet;               // 当前湿度
    int    open;               // 当前继电器状态：0=关闭，1=开启
    int    speed;              // 当前电机转速：-100~100

    /* ---- 云端下发的待写请求（只有open/speed接受云端写） ---- */
    int write_pending;      // bit0=open待写 bit1=speed待写
    int write_open;           // 待写入的继电器目标值
    int write_speed;          // 待写入的电机转速目标值

    /* ---- 立即上报标志：写入生效后置1，MQTT线程检测到就立刻上报，
     *      不必等满REPORT_INTERVAL秒的周期 ---- */
    int report_dirty;

    pthread_mutex_t lock;   // 保护共享数据的互斥锁
    pthread_cond_t  cond;   // 条件变量，用于通知Modbus线程有写入请求
} shared_data_t;

void shared_init(shared_data_t *shared);
void shared_destroy(shared_data_t *shared);

#endif