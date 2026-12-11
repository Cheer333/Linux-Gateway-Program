#ifndef TIMER_H
#define TIMER_H

#include <signal.h>
#include <sys/time.h>

// 初始化定时器，每隔 interval_sec 秒触发一次 SIGALRM
int timer_init(int interval_sec);

// 定时器触发标志，由信号处理函数设置，主程序检查
extern volatile sig_atomic_t timer_tick;

#endif