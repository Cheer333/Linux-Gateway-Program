#include "timer.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>

volatile sig_atomic_t timer_tick = 0;

static void timer_handler(int sig) {
    // 仅仅设置标志，不做其他操作（避免在信号处理中调用不安全函数）
    timer_tick = 1;
};

int timer_init(int interval_sec) {
    struct itimerval tick;
    memset(&tick, 0, sizeof(tick));

    // 设置初始延迟和间隔
    tick.it_value.tv_sec = interval_sec;//
    tick.it_value.tv_usec = 0;
    tick.it_interval.tv_sec = interval_sec;
    tick.it_interval.tv_usec = 0;

    // 注册信号处理函数
    struct sigaction sa;
    sa.sa_handler = timer_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGALRM, &sa, NULL) == -1) {
        perror("sigaction");
        return -1;
    }

    if (setitimer(ITIMER_REAL, &tick, NULL) == -1) {
        perror("setitimer");
        return -1;
    }

    return 0;
}