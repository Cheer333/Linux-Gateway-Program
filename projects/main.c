#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#include "MQTTClient.h"
#include "cJSON.h"
#include "modbusmaster.h"
#include "shared.h"

// OneNET 平台配置（与项目一 STM32/ESP8266 使用同一产品/设备）
#define ONENET_SERVER    "tcp://183.230.102.116:1883"
#define ONENET_CLIENTID  "test1"
#define ONENET_USERNAME  "u1mP8LUNQx"
#define ONENET_PASSWORD  "version=2018-10-31&res=products%2Fu1mP8LUNQx%2Fdevices%2Ftest1&et=1958243260&method=md5&sign=j1lVDF5CsOtGf%2B2z%2BOLdgg%3D%3D"
#define TOPIC_POST       "$sys/u1mP8LUNQx/test1/thing/property/post"
#define TOPIC_SET        "$sys/u1mP8LUNQx/test1/thing/property/set"
#define TOPIC_SET_REPLY  "$sys/u1mP8LUNQx/test1/thing/property/set_reply"
#define REPORT_INTERVAL  5   // 正常上报间隔（秒）
#define DIRTY_POLL_MS    200 // report_dirty检测粒度：写入生效后最多等这么久就会被下一次轮询发现

/* OneNet物模型属性名，需与OneNet后台物模型定义/esp8266.ino完全一致 */
#define PROP_TEMPERATURE "temperature"
#define PROP_WET         "wet"
#define PROP_OPEN        "open"
#define PROP_SPEED       "speed"

// 共享数据
static shared_data_t shared;

// 运行标志
static volatile int running = 1;

// 信号处理
void handle_signal(int sig) {
    (void)sig;
    running = 0;
}

// 构建并发送一次完整的四字段属性上报，返回0成功/-1失败
static int publish_report(MQTTClient client) {
    pthread_mutex_lock(&shared.lock);
    double temperature = shared.temperature;
    double wet          = shared.wet;
    int    open_state   = shared.open;
    int    speed        = shared.speed;
    pthread_mutex_unlock(&shared.lock);

    cJSON *root = cJSON_CreateObject();
    cJSON *params = cJSON_CreateObject();
    cJSON *temp_obj  = cJSON_CreateObject();
    cJSON *wet_obj   = cJSON_CreateObject();
    cJSON *open_obj  = cJSON_CreateObject();
    cJSON *speed_obj = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "id", "1");
    cJSON_AddStringToObject(root, "version", "1.0");

    cJSON_AddNumberToObject(temp_obj, "value", temperature);
    cJSON_AddNumberToObject(wet_obj, "value", wet);
    cJSON_AddNumberToObject(open_obj, "value", open_state);
    cJSON_AddNumberToObject(speed_obj, "value", speed);

    cJSON_AddItemToObject(params, PROP_TEMPERATURE, temp_obj);
    cJSON_AddItemToObject(params, PROP_WET, wet_obj);
    cJSON_AddItemToObject(params, PROP_OPEN, open_obj);
    cJSON_AddItemToObject(params, PROP_SPEED, speed_obj);
    cJSON_AddItemToObject(root, "params", params);

    char *payload = cJSON_PrintUnformatted(root);
    MQTTClient_message pubmsg = MQTTClient_message_initializer;
    pubmsg.payload = payload;
    pubmsg.payloadlen = strlen(payload);
    pubmsg.qos = 1;

    MQTTClient_deliveryToken token;
    int rc = MQTTClient_publishMessage(client, TOPIC_POST, &pubmsg, &token);
    if (rc == MQTTCLIENT_SUCCESS) {
        MQTTClient_waitForCompletion(client, token, 5000);
        printf("[MQTT] 上报 温度=%.1f 湿度=%.1f 继电器=%d 电机=%d\n",
               temperature, wet, open_state, speed);
    } else {
        printf("[MQTT] 上报失败, rc=%d\n", rc);
    }

    cJSON_Delete(root);
    free(payload);
    return (rc == MQTTCLIENT_SUCCESS) ? 0 : -1;
}

// 发送属性设置响应（收到set指令后的确认回复，OneNet协议要求）
void send_set_response(MQTTClient client, const char *msg_id) {
    pthread_mutex_lock(&shared.lock);
    double temperature = shared.temperature;
    double wet          = shared.wet;
    int    open_state   = shared.open;
    int    speed        = shared.speed;
    pthread_mutex_unlock(&shared.lock);

    cJSON *root = cJSON_CreateObject();
    cJSON *data = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "id", msg_id);
    cJSON_AddNumberToObject(root, "code", 200);
    cJSON_AddStringToObject(root, "msg", "success");
    cJSON_AddNumberToObject(data, PROP_TEMPERATURE, temperature);
    cJSON_AddNumberToObject(data, PROP_WET, wet);
    cJSON_AddNumberToObject(data, PROP_OPEN, open_state);
    cJSON_AddNumberToObject(data, PROP_SPEED, speed);
    cJSON_AddItemToObject(root, "data", data);

    char *payload = cJSON_PrintUnformatted(root);
    MQTTClient_message pubmsg = MQTTClient_message_initializer;
    pubmsg.payload = payload;
    pubmsg.payloadlen = strlen(payload);
    pubmsg.qos = 1;

    MQTTClient_deliveryToken token;
    MQTTClient_publishMessage(client, TOPIC_SET_REPLY, &pubmsg, &token);
    MQTTClient_waitForCompletion(client, token, 5000);
    printf("已回复设置命令，ID: %s\n", msg_id);

    cJSON_Delete(root);
    free(payload);
}

// 下行消息到达回调（在MQTT库的线程中执行）
int msgarrvd(void *context, char *topicName, int topicLen, MQTTClient_message *msg) {
    (void)topicLen;
    char *payload = (char*)msg->payload;
    cJSON *root = cJSON_Parse(payload);
    if (!root) {
        printf("JSON 解析失败\n");
        goto cleanup;
    }

    cJSON *id = cJSON_GetObjectItem(root, "id");
    cJSON *params = cJSON_GetObjectItem(root, "params");
    if (!id || id->type != cJSON_String || !params) {
        printf("消息缺少 id 或 params 字段\n");
        goto cleanup;
    }

    {
        int updated = 0;

        // 继电器设置
        cJSON *open_req = cJSON_GetObjectItem(params, PROP_OPEN);
        if (open_req && open_req->type == cJSON_Number) {
            int new_open = (int)open_req->valuedouble;
            pthread_mutex_lock(&shared.lock);
            shared.write_open = new_open ? 1 : 0;
            shared.write_pending |= 1;  // bit0 表示继电器待写
            pthread_mutex_unlock(&shared.lock);
            updated = 1;
        }

        // 电机转速设置
        cJSON *speed_req = cJSON_GetObjectItem(params, PROP_SPEED);
        if (speed_req && speed_req->type == cJSON_Number) {
            int new_speed = (int)speed_req->valuedouble;
            if (new_speed > 100) new_speed = 100;
            if (new_speed < -100) new_speed = -100;
            pthread_mutex_lock(&shared.lock);
            shared.write_speed = new_speed;
            shared.write_pending |= 2;  // bit1 表示电机待写
            pthread_mutex_unlock(&shared.lock);
            updated = 1;
        }

        if (updated) {
            pthread_mutex_lock(&shared.lock);
            pthread_cond_signal(&shared.cond);  // 唤醒Modbus线程立即执行写入
            pthread_mutex_unlock(&shared.lock);

            /* 注意：这里回复的是收到指令时的当前值（可能还没写入完成），
             * modism真正写入成功后，report_dirty会被置位，
             * MQTT线程最多DIRTY_POLL_MS后就会检测到并立即补发一次
             * 完整上报，届时OneNet属性页面才会刷新为下发后的新值 */
            send_set_response((MQTTClient)context, id->valuestring);
        }
    }

cleanup:
    if (root) cJSON_Delete(root);
    MQTTClient_freeMessage(&msg);
    MQTTClient_free(topicName);
    return 1;
}

// MQTT 线程函数
void *mqtt_thread_func(void *arg) {
    (void)arg;
    MQTTClient client;
    MQTTClient_connectOptions conn_opts = MQTTClient_connectOptions_initializer;

    MQTTClient_create(&client, ONENET_SERVER, ONENET_CLIENTID,
                      MQTTCLIENT_PERSISTENCE_NONE, NULL);
    MQTTClient_setCallbacks(client, client, NULL, msgarrvd, NULL);

    conn_opts.keepAliveInterval = 60;
    conn_opts.cleansession = 1;
    conn_opts.username = ONENET_USERNAME;
    conn_opts.password = ONENET_PASSWORD;

    if (MQTTClient_connect(client, &conn_opts) != MQTTCLIENT_SUCCESS) {
        printf("OneNET 连接失败\n");
        running = 0;
        return NULL;
    }
    printf("已连接到 OneNET\n");

    if (MQTTClient_subscribe(client, TOPIC_SET, 1) != MQTTCLIENT_SUCCESS) {
        printf("订阅失败\n");
    } else {
        printf("已订阅主题: %s\n", TOPIC_SET);
    }

    while (running) {
        publish_report(client);

        /* 原来这里是 sleep(REPORT_INTERVAL) 死等整个周期。
         * 现在拆成 DIRTY_POLL_MS 一段的小睡眠，期间一旦发现
         * report_dirty被置位（modism写入成功），立刻跳出等待、
         * 提前进入下一轮循环重新上报，而不必等满REPORT_INTERVAL秒。
         * 这样云端下发 open/speed 后，OneNet属性页面能在
         * 约DIRTY_POLL_MS内看到刷新，而不是最多等5秒。 */
        int elapsed_ms = 0;
        int dirty = 0;
        while (elapsed_ms < REPORT_INTERVAL * 1000 && running) {
            usleep(DIRTY_POLL_MS * 1000);
            elapsed_ms += DIRTY_POLL_MS;

            pthread_mutex_lock(&shared.lock);
            if (shared.report_dirty) {
                shared.report_dirty = 0;
                dirty = 1;
            }
            pthread_mutex_unlock(&shared.lock);

            if (dirty) break;
        }
    }

    MQTTClient_disconnect(client, 5000);
    MQTTClient_destroy(&client);
    printf("MQTT 线程退出\n");
    return NULL;
}

// Modbus 线程函数
/*
 * 双向同步：
 *  - 超时分支（没有云端写请求）：周期性读取温度/湿度/继电器/电机
 *    四个寄存器，同步到 shared。这样modism本地被人工修改的值
 *    也能反映到 shared，下一轮MQTT上报就会带上新值。
 *  - 唤醒分支（收到云端 open/speed 下发）：执行 Modbus 写入，
 *    成功后立即更新 shared 缓存并置位 report_dirty，
 *    MQTT线程最多DIRTY_POLL_MS后就会检测到并立即补报一次，
 *    不必等满REPORT_INTERVAL秒。
 */
void *modbus_thread_func(void *arg) {
    (void)arg;
    struct timespec timeout;

    while (running) {
        pthread_mutex_lock(&shared.lock);
        clock_gettime(CLOCK_REALTIME, &timeout);
        timeout.tv_sec += REPORT_INTERVAL;

        int ret = pthread_cond_timedwait(&shared.cond, &shared.lock, &timeout);
        if (ret == ETIMEDOUT) {
            // 超时：没有云端写请求，执行周期性读取
            pthread_mutex_unlock(&shared.lock);

            double t = modbus_read_temperature();
            int    w = modbus_read_wet();
            int    o = modbus_read_open();
            int    s = modbus_read_speed();

            pthread_mutex_lock(&shared.lock);
            if (t >= 0)                shared.temperature = t;
            if (w >= 0)                 shared.wet          = (double)w / 10.0;
            if (o == 0 || o == 1)       shared.open         = o;
            if (s >= -100 && s <= 100)  shared.speed        = s;
            double t_snap = shared.temperature;
            double w_snap = shared.wet;
            int    o_snap = shared.open;
            int    s_snap = shared.speed;
            pthread_mutex_unlock(&shared.lock);

            if (t < 0 && w < 0 && o < 0 && (s < -100 || s > 100))
                printf("[Modbus] 本轮全部读取失败，保持缓存值\n");
            else
                printf("[Modbus] 读取 温度=%.1f 湿度=%.1f 继电器=%d 电机=%d\n",
                       t_snap, w_snap, o_snap, s_snap);

        } else if (ret == 0) {
            // 被信号唤醒：有云端下发的写入请求
            int pending    = shared.write_pending;
            int wopen      = shared.write_open;
            int wspeed     = shared.write_speed;
            shared.write_pending = 0;
            pthread_mutex_unlock(&shared.lock);

            int wrote_any = 0;

            if (pending & 1) {  // 继电器待写
                if (modbus_write_open(wopen) == 0) {
                    printf("[Modbus] 继电器写入成功: %d\n", wopen);
                    pthread_mutex_lock(&shared.lock);
                    shared.open = wopen;
                    pthread_mutex_unlock(&shared.lock);
                    wrote_any = 1;
                } else {
                    printf("[Modbus] 继电器写入失败\n");
                }
            }
            if (pending & 2) {  // 电机待写
                if (modbus_write_speed(wspeed) == 0) {
                    printf("[Modbus] 电机写入成功: %d\n", wspeed);
                    pthread_mutex_lock(&shared.lock);
                    shared.speed = wspeed;
                    pthread_mutex_unlock(&shared.lock);
                    wrote_any = 1;
                } else {
                    printf("[Modbus] 电机写入失败\n");
                }
            }

            if (wrote_any) {
                pthread_mutex_lock(&shared.lock);
                shared.report_dirty = 1;  // 通知MQTT线程立即补报一次
                pthread_mutex_unlock(&shared.lock);
            }
        } else {
            pthread_mutex_unlock(&shared.lock);
            printf("[Modbus] 条件变量错误\n");
        }
    }
    printf("Modbus 线程退出\n");
    return NULL;
}

int main() {
    pthread_t mqtt_thread, modbus_thread;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    shared_init(&shared);

    if (modbus_init() != 0) {
        printf("Modbus 初始化失败，将使用缓存值\n");
    }

    if (pthread_create(&mqtt_thread, NULL, mqtt_thread_func, NULL) != 0) {
        perror("pthread_create mqtt");
        return 1;
    }

    if (pthread_create(&modbus_thread, NULL, modbus_thread_func, NULL) != 0) {
        perror("pthread_create modbus");
        running = 0;
        return 1;
    }

    pthread_join(mqtt_thread, NULL);
    pthread_join(modbus_thread, NULL);

    modbus_cleanup();
    shared_destroy(&shared);
    printf("程序退出\n");
    return 0;
}