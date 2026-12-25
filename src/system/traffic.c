/**
 * @file traffic.c
 * @brief 流量统计与限额控制实现（C2000-500 复用原厂 statistics 服务与 mgdb）
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "mongoose.h"
#include "traffic.h"
#include "exec_utils.h"
#include "http_utils.h"
#include "json_builder.h"

/* 去除字符串首尾空白 */
static void trim_whitespace(char *s) {
    if (!s) return;
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

/* 读取 mgdb 字符串键 */
static int mgdb_get_str(const char *key, char *buf, size_t size) {
    if (!key || !buf || size == 0) return -1;
    buf[0] = '\0';
    if (run_command(buf, size, "mgdb_tool", "-s", "get", key, NULL) != 0) {
        buf[0] = '\0';
        return -1;
    }
    trim_whitespace(buf);
    if (buf[0] == '\0' || strcmp(buf, "ERROR") == 0) {
        buf[0] = '\0';
        return -1;
    }
    return 0;
}

/* 读取 mgdb 64位整数键 */
static long long mgdb_get_ll(const char *key) {
    char buf[64];
    if (mgdb_get_str(key, buf, sizeof(buf)) != 0) return 0;
    char *end = NULL;
    long long val = strtoll(buf, &end, 10);
    if (end == buf || val < 0) return 0;
    return val;
}

/* 判断当前卡槽是否为内置卡 (slot 2/3 -> esim, slot 1 -> 外置 sim) */
static int is_esim_slot(void) {
    char slot[32];
    if (mgdb_get_str("mnet_sim_slot", slot, sizeof(slot)) != 0) {
        return 0;
    }
    return (strcmp(slot, "2") == 0 || strcmp(slot, "3") == 0) ? 1 : 0;
}

/* 拼接当前卡槽对应的 statistics mgdb 键名 */
static void build_stat_key(char *buf, size_t size, int is_esim, const char *suffix) {
    snprintf(buf, size, "%s%s", is_esim ? "statistics_e_" : "statistics_", suffix);
}

/* 调用原厂本地 HTTP 接口 */
static int post_factory_statistics(const char *path, const char *body) {
    char url[128];
    char output[512];
    snprintf(url, sizeof(url), "http://127.0.0.1%s", path);
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST", url,
                    "-H", "Content-Type: application/json",
                    "-d", body, NULL) != 0) {
        return -1;
    }
    if (strstr(output, "\"retcode\":0") == NULL &&
        strstr(output, "\"retcode\": 0") == NULL) {
        return -1;
    }
    return 0;
}

/* 将原厂 data_limit + data_limit_unit 换算为字节数 */
static long long limit_to_bytes(const char *val_str, const char *unit_str) {
    if (!val_str || val_str[0] == '\0') return 0;
    double val = strtod(val_str, NULL);
    if (val <= 0.0) return 0;

    double mul = 1048576.0; /* 默认 MB */
    if (unit_str && unit_str[0] != '\0') {
        if (strcasecmp(unit_str, "B") == 0) {
            mul = 1.0;
        } else if (strcasecmp(unit_str, "KB") == 0) {
            mul = 1024.0;
        } else if (strcasecmp(unit_str, "MB") == 0) {
            mul = 1048576.0;
        } else if (strcasecmp(unit_str, "GB") == 0) {
            mul = 1073741824.0;
        } else if (strcasecmp(unit_str, "TB") == 0) {
            mul = 1099511627776.0;
        }
    }
    return (long long)(val * mul + 0.5);
}

/* 格式化字节数 */
static void format_bytes(long long bytes, char *buf, size_t size) {
    const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int idx = 0;
    double value = (double)(bytes < 0 ? 0 : bytes);
    while (value >= 1024.0 && idx < 4) {
        value /= 1024.0;
        idx++;
    }
    snprintf(buf, size, "%.3f %s", value, units[idx]);
}

/* 初始化流量统计（原厂 statistics 守护进程已常驻，无需启动 vnstatd 或轮询线程） */
void init_traffic(void) {
    printf("流量统计已初始化（复用原厂 statistics 服务）\n");
}

/* GET /api/get/Total - 获取当前卡槽的原厂持久化流量统计 */
void handle_get_traffic_total(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_GET(c, hm);

    int esim = is_esim_slot();
    char key_rx[64], key_tx[64], key_total[64];
    build_stat_key(key_rx, sizeof(key_rx), esim, "rx_bytes");
    build_stat_key(key_tx, sizeof(key_tx), esim, "tx_bytes");
    build_stat_key(key_total, sizeof(key_total), esim, "total_bytes");

    long long rx = mgdb_get_ll(key_rx);
    long long tx = mgdb_get_ll(key_tx);
    long long total = mgdb_get_ll(key_total);
    if (total < rx + tx) {
        total = rx + tx;
    }

    char rx_str[32], tx_str[32], total_str[32];
    format_bytes(rx, rx_str, sizeof(rx_str));
    format_bytes(tx, tx_str, sizeof(tx_str));
    format_bytes(total, total_str, sizeof(total_str));

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_str(j, "rx", rx_str);
    json_add_str(j, "tx", tx_str);
    json_add_str(j, "total", total_str);
    json_add_str(j, "cum_rx", rx_str);
    json_add_str(j, "cum_tx", tx_str);
    json_add_str(j, "cum_total", total_str);
    json_add_long(j, "rx_bytes", rx);
    json_add_long(j, "tx_bytes", tx);
    json_add_long(j, "total_bytes", total);
    json_add_str(j, "sim_type", esim ? "esim" : "sim");
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}

/* GET /api/get/set - 获取当前卡槽的原厂流量限制与自动清零配置 */
void handle_get_traffic_config(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_GET(c, hm);

    int esim = is_esim_slot();
    char key[64];
    char master_sw[16] = {0};
    char mgmt_sw[16] = {0};
    char limit_val[32] = {0};
    char limit_unit[16] = {0};
    char auto_clean_sw[16] = {0};
    char auto_clean_day[16] = {0};
    char next_clear[64] = {0};

    build_stat_key(key, sizeof(key), esim, "master_switch");
    mgdb_get_str(key, master_sw, sizeof(master_sw));

    build_stat_key(key, sizeof(key), esim, "mgmt_switch");
    mgdb_get_str(key, mgmt_sw, sizeof(mgmt_sw));

    build_stat_key(key, sizeof(key), esim, "data_limit");
    mgdb_get_str(key, limit_val, sizeof(limit_val));

    build_stat_key(key, sizeof(key), esim, "data_limit_unit");
    mgdb_get_str(key, limit_unit, sizeof(limit_unit));

    build_stat_key(key, sizeof(key), esim, "auto_clean_switch");
    mgdb_get_str(key, auto_clean_sw, sizeof(auto_clean_sw));

    build_stat_key(key, sizeof(key), esim, "auto_clean_day");
    mgdb_get_str(key, auto_clean_day, sizeof(auto_clean_day));

    build_stat_key(key, sizeof(key), esim, "next_clear_date");
    mgdb_get_str(key, next_clear, sizeof(next_clear));

    int switch_on = (strcasecmp(master_sw, "on") == 0 &&
                     strcasecmp(mgmt_sw, "on") == 0) ? 1 : 0;
    long long much = limit_to_bytes(limit_val, limit_unit);
    int reset_enabled = (strcasecmp(auto_clean_sw, "on") == 0) ? 1 : 0;
    int reset_day = atoi(auto_clean_day);
    if (reset_day < 1 || reset_day > 31) reset_day = 1;

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_long(j, "much", much);
    json_add_int(j, "switch", switch_on);
    json_add_int(j, "reset_enabled", reset_enabled);
    json_add_int(j, "reset_day", reset_day);
    json_add_str(j, "next_clear_date", next_clear);
    json_add_str(j, "sim_type", esim ? "esim" : "sim");
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}

/* POST /api/set/total - 设置流量限制/清零日，或清除当前卡槽统计 */
void handle_set_traffic_limit(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_POST(c, hm);

    int esim = is_esim_slot();
    const char *clear_path = esim ? "/action/statistics_clear_dsflow_esim"
                                  : "/action/statistics_clear_dsflow";
    const char *set_path = esim ? "/action/statistics_set_dsflow_esim"
                                : "/action/statistics_set_dsflow";

    long switch_val = mg_json_get_long(hm->body, "$.switch", -1);
    long long much_val = mg_json_get_long(hm->body, "$.much", -1);
    long reset_enabled_val = mg_json_get_long(hm->body, "$.reset_enabled", -1);
    long reset_day_val = mg_json_get_long(hm->body, "$.reset_day", -1);

    /* 无 switch/much 参数时，调用原厂清零接口 */
    if (switch_val < 0 || much_val < 0) {
        if (post_factory_statistics(clear_path, "{}") != 0) {
            HTTP_ERROR(c, 500, "调用原厂流量清零接口失败");
            return;
        }
        JsonBuilder *j = json_new();
        json_obj_open(j);
        json_add_bool(j, "success", 1);
        json_add_str(j, "msg", "Clean ok");
        json_obj_close(j);
        HTTP_OK_FREE(c, json_finish(j));
        return;
    }

    /* 读取当前自动清零配置作为缺省值 */
    char key[64];
    char cur_clean_sw[16] = {0};
    char cur_clean_day[16] = {0};
    build_stat_key(key, sizeof(key), esim, "auto_clean_switch");
    mgdb_get_str(key, cur_clean_sw, sizeof(cur_clean_sw));
    build_stat_key(key, sizeof(key), esim, "auto_clean_day");
    mgdb_get_str(key, cur_clean_day, sizeof(cur_clean_day));

    int reset_enabled = (reset_enabled_val >= 0)
                            ? (reset_enabled_val ? 1 : 0)
                            : (strcasecmp(cur_clean_sw, "on") == 0 ? 1 : 0);
    int reset_day = (reset_day_val >= 1 && reset_day_val <= 31)
                        ? (int)reset_day_val
                        : atoi(cur_clean_day);
    if (reset_day < 1 || reset_day > 31) reset_day = 1;

    char limit_str[32];
    const char *limit_unit = "MB";
    const char *overtake_action = "0"; /* 0=None, 1=Rate_Limit, 2=NetEnd */

    if (switch_val != 0 && much_val > 0) {
        if (much_val >= 1073741824LL) {
            snprintf(limit_str, sizeof(limit_str), "%.2f",
                     (double)much_val / 1073741824.0);
            limit_unit = "GB";
        } else {
            double mb = (double)much_val / 1048576.0;
            if (mb < 1.0) mb = 1.0;
            snprintf(limit_str, sizeof(limit_str), "%.2f", mb);
            limit_unit = "MB";
        }
        overtake_action = "2"; /* NetEnd: 超限断开移动数据 */
    } else {
        snprintf(limit_str, sizeof(limit_str), "0");
        limit_unit = "MB";
        overtake_action = "0";
    }

    /* 第一步：以 master_switch=on + mgmt_switch=on 写入全部月度与自动清零参数 */
    char body[768];
    snprintf(body, sizeof(body),
             "{\"statistics_set_mode\":\"month\","
             "\"statistics_master_switch\":\"on\","
             "\"statistics_cfg_type\":\"base\","
             "\"statistics_mgmt_switch\":\"on\","
             "\"statistics_threshold_percent\":\"80\","
             "\"statistics_data_limit\":\"%s\","
             "\"statistics_data_limit_unit\":\"%s\","
             "\"statistics_overtake_action\":\"%s\","
             "\"statistics_rate_limit\":\"384\","
             "\"statistics_rate_unit\":\"Kbps\","
             "\"statistics_billing_day\":\"%d\","
             "\"statistics_notify_switch\":\"off\","
             "\"statistics_auto_clean_switch\":\"%s\","
             "\"statistics_auto_clean_mode\":\"3\","
             "\"statistics_auto_clean_day\":\"%d\"}",
             limit_str, limit_unit, overtake_action,
             reset_day, reset_enabled ? "on" : "off", reset_day);

    if (post_factory_statistics(set_path, body) != 0) {
        HTTP_ERROR(c, 500, "调用原厂流量配置接口失败");
        return;
    }

    /* 第二步：若用户关闭流量限制，则关闭 master_switch（保留刚更新的自动清零规则） */
    if (switch_val == 0) {
        snprintf(body, sizeof(body),
                 "{\"statistics_set_mode\":\"month\","
                 "\"statistics_master_switch\":\"off\","
                 "\"statistics_cfg_type\":\"base\","
                 "\"statistics_mgmt_switch\":\"off\","
                 "\"statistics_threshold_percent\":\"80\","
                 "\"statistics_data_limit\":\"0\","
                 "\"statistics_data_limit_unit\":\"MB\","
                 "\"statistics_overtake_action\":\"0\","
                 "\"statistics_rate_limit\":\"384\","
                 "\"statistics_rate_unit\":\"Kbps\","
                 "\"statistics_billing_day\":\"%d\","
                 "\"statistics_notify_switch\":\"off\","
                 "\"statistics_auto_clean_switch\":\"%s\","
                 "\"statistics_auto_clean_mode\":\"3\","
                 "\"statistics_auto_clean_day\":\"%d\"}",
                 reset_day, reset_enabled ? "on" : "off", reset_day);

        if (post_factory_statistics(set_path, body) != 0) {
            HTTP_ERROR(c, 500, "关闭原厂流量限制开关失败");
            return;
        }
    }

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_bool(j, "success", 1);
    json_add_str(j, "msg", "added ok");
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}
