/**
 * @file modem.c
 * @brief Modem control (Go: system/modem.go)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "modem.h"
#include "sysinfo.h"
#include "ofono.h"
#include "exec_utils.h"

/* 有效的网络模式 */
static const char *valid_modes[] = {"lte_only", "nr_5g_only", "nr_5g_lte_auto", "nsa_only", NULL};
static const char *valid_slots[] = {"slot1", "slot2", "slot3", NULL};

int is_valid_network_mode(const char *mode) {
    if (!mode) return 0;
    for (int i = 0; valid_modes[i]; i++) {
        if (strcmp(mode, valid_modes[i]) == 0) return 1;
    }
    return 0;
}

int is_valid_slot(const char *slot) {
    if (!slot) return 0;
    for (int i = 0; valid_slots[i]; i++) {
        if (strcmp(slot, valid_slots[i]) == 0) return 1;
    }
    return 0;
}

int get_network_mode_code(const char *mode) {
    if (!mode) return -1;
    if (strcmp(mode, "lte_only") == 0) return MODE_LTE_ONLY;
    if (strcmp(mode, "nr_5g_only") == 0) return MODE_NR_5G_ONLY;
    if (strcmp(mode, "nr_5g_lte_auto") == 0) return MODE_NR_5G_LTE_AUTO;
    if (strcmp(mode, "nsa_only") == 0) return MODE_NSA_ONLY;
    return -1;
}

int set_network_mode(const char *mode) {
    return set_network_mode_for_slot(mode, NULL);
}

int set_network_mode_for_slot(const char *mode, const char *slot) {
    char ril_path[32];
    int mode_code;

    if (!is_valid_network_mode(mode)) {
        return -1;
    }

    mode_code = get_network_mode_code(mode);
    if (mode_code < 0) return -1;

    if (!slot || strlen(slot) == 0) {
        char slot_name[16];
        if (get_current_slot(slot_name, ril_path) != 0 || 
            strcmp(ril_path, "unknown") == 0 || strlen(ril_path) == 0) {
            return -1;
        }
    } else {
        if (strcmp(slot, "slot1") == 0) {
            strcpy(ril_path, "/ril_0");
        } else if (strcmp(slot, "slot2") == 0) {
            strcpy(ril_path, "/ril_1");
        } else {
            return -1;
        }
    }

    if (ofono_network_set_mode_sync(ril_path, mode_code, OFONO_TIMEOUT_MS) != 0) {
        return -1;
    }

    return 0;
}

extern int ofono_is_initialized(void);

int switch_slot(const char *slot) {
    int slot_num = 0;
    char body[64];
    char output[512];

    if (!is_valid_slot(slot)) {
        return -1;
    }

    if (strcmp(slot, "slot1") == 0) slot_num = 1;
    else if (strcmp(slot, "slot2") == 0) slot_num = 2;
    else if (strcmp(slot, "slot3") == 0) slot_num = 3;
    else return -1;

    /* 复用 C2000-500 官方切卡接口（自动联动 phychannel、gpio181 与 oFono） */
    snprintf(body, sizeof(body), "{\"mnet_sim_slot\":%d}", slot_num);
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST",
                    "http://127.0.0.1/action/mnet_set_sim_slot",
                    "-H", "Content-Type: application/json",
                    "-d", body, NULL) != 0) {
        return -1;
    }

    /* 校验 mgdb 状态 */
    char check[32];
    if (run_command(check, sizeof(check), "mgdb_tool", "-s", "get", "mnet_sim_slot", NULL) == 0) {
        int cur = 0;
        if (sscanf(check, "%d", &cur) == 1 && cur != slot_num) {
            return -1;
        }
    }

    /* 重启数据连接监听以适应新卡槽 */
    if (ofono_is_data_monitor_running()) {
        printf("[Modem] 切卡完成，重启数据连接监听...\n");
        ofono_stop_data_monitor();
        ofono_start_data_monitor();
    }

    return 0;
}
