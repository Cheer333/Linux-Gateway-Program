#include <stdio.h>
#include <signal.h>
#include <unistd.h>

// 注意：这个处理函数有3个参数
void my_handler(int sig, siginfo_t *info, void *context) {
    printf("====================\n");
    printf("收到信号: %d\n", sig);
    printf("谁发的: PID=%d\n", info->si_pid);      // 发送者的进程ID
    printf("谁发的: UID=%d\n", info->si_uid);      // 发送者的用户ID
    printf("附带的数据: %d\n", info->si_value.sival_int);  // 附带的数据
    printf("====================\n");
}

int main() {
    struct sigaction act;
    
    // 第1步：使用 sa_sigaction，而不是 sa_handler
    act.sa_sigaction = my_handler;
    
    // 第2步：清空屏蔽集
    sigemptyset(&act.sa_mask);
    
    // 第3步：必须设置 SA_SIGINFO 标志！
    act.sa_flags = SA_SIGINFO;
    
    // 第4步：注册信号处理（用 SIGUSR1 这个自定义信号）
    sigaction(SIGUSR1, &act, NULL);
    
    printf("程序启动，PID=%d\n", getpid());
    printf("在另一个终端用 kill 命令测试：\n");
    printf("  kill -USR1 %d\n", getpid());
    
    while(1) {
        pause();
    }
    
    return 0;
}