#ifndef MODBUSMASTER_H
#define MODBUSMASTER_H

/*
 * 寄存器地址映射（与项目一 STM32/Modbus TCP从机保持一致）：
 *   0x0000 温度(temperature) x10   （只读）
 *   0x0001 湿度(wet) x10           （只读）
 *   0x0002 继电器(open)            （读写，0/1）
 *   0x0003 电机转速(speed)         （读写，-100~100）
 */

int modbus_init(void);

/* 读接口：失败返回负数。
 * speed 合法范围含负数，与"负数即失败"冲突，
 * 因此 modbus_read_speed 失败时返回越界哨兵值 -1000，
 * 调用方按 (v < -100 || v > 100) 判断失败 */
double modbus_read_temperature(void);
int    modbus_read_wet(void);
int    modbus_read_open(void);
int    modbus_read_speed(void);

/* 写接口：成功返回0，失败返回-1 */
int modbus_write_open(int value);
int modbus_write_speed(int value);

void modbus_cleanup(void);

#endif