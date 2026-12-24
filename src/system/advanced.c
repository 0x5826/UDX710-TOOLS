/**
 * @file advanced.c
 * @brief 高级网络功能实现 (Go: handlers/advanced.go)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <glib.h>
#include "mongoose.h"
#include "advanced.h"
#include "dbus_core.h"
#include "exec_utils.h"
#include "http_utils.h"
#include "ofono.h"
#include "json_builder.h"

/* 频段映射结构 */
typedef struct {
    const char *name;
    const char *label;
    const char *mode;  /* "4G" or "5G" */
    const char *type;  /* "TDD" or "FDD" */
    int value;
} BandMapping;

/* 频段映射表 (SRB877-CB / UDX710 实测: N8=32, N78=512) */
static const BandMapping band_map[] = {
    {"TDD_34", "B34", "4G", "TDD", 2},
    {"TDD_38", "B38", "4G", "TDD", 32},
    {"TDD_39", "B39", "4G", "TDD", 64},
    {"TDD_40", "B40", "4G", "TDD", 128},
    {"TDD_41", "B41", "4G", "TDD", 256},
    {"FDD_01", "B1",  "4G", "FDD", 1},
    {"FDD_03", "B3",  "4G", "FDD", 4},
    {"FDD_05", "B5",  "4G", "FDD", 16},
    {"FDD_08", "B8",  "4G", "FDD", 128},
    {"N01",    "N1",  "5G", "FDD", 1},
    {"N08",    "N8",  "5G", "FDD", 32},
    {"N28",    "N28", "5G", "FDD", 512},
    {"N41",    "N41", "5G", "TDD", 16},
    {"N77",    "N77", "5G", "TDD", 128},
    {"N78",    "N78", "5G", "TDD", 512},
    {"N79",    "N79", "5G", "TDD", 1024},
    {NULL, NULL, NULL, NULL, 0}
};

/* 解析 4G SPLBAND 输出: +SPLBAND: 0,tdd,0,fdd,0 */
static int parse_splband_4g(const char *output, int *tdd, int *fdd) {
    *tdd = 0;
    *fdd = 0;
    if (!output || output[0] == '\0') return 0;
    const char *p = strstr(output, "+SPLBAND:");
    if (!p) return 0;
    return sscanf(p, "+SPLBAND: 0,%d,0,%d,0", tdd, fdd) == 2;
}

/* 解析 5G SPLBAND 输出: +SPLBAND: fdd,0,tdd,0 */
static int parse_splband_5g(const char *output, int *fdd, int *tdd) {
    *fdd = 0;
    *tdd = 0;
    if (!output || output[0] == '\0') return 0;
    const char *p = strstr(output, "+SPLBAND:");
    if (!p) return 0;
    return sscanf(p, "+SPLBAND: %d,0,%d,0", fdd, tdd) == 2;
}

/* GET /api/bands - 动态查询实际支持频段及锁定状态 */
void handle_get_bands(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_GET(c, hm);

    char *result4G = NULL, *result5G = NULL;
    char *cap4G = NULL, *cap5G = NULL;
    int tdd4G = 0, fdd4G = 0, fdd5G = 0, tdd5G = 0;
    int cap_tdd4G = 0, cap_fdd4G = 0, cap_fdd5G = 0, cap_tdd5G = 0;
    int has_cap4G = 0, has_cap5G = 0;

    printf("开始获取频段锁定状态及硬件能力...\n");

    /* 查询4G/5G实际支持能力 (SRB877-CB: AT+SPLBAND=5 / AT+SPLBAND=4) */
    if (execute_at("AT+SPLBAND=5", &cap4G) == 0) {
        has_cap4G = parse_splband_4g(cap4G, &cap_tdd4G, &cap_fdd4G);
        printf("4G频段能力查询结果: %s (tdd=%d, fdd=%d)\n", cap4G ? cap4G : "", cap_tdd4G, cap_fdd4G);
    }
    if (execute_at("AT+SPLBAND=4", &cap5G) == 0) {
        has_cap5G = parse_splband_5g(cap5G, &cap_fdd5G, &cap_tdd5G);
        printf("5G频段能力查询结果: %s (fdd=%d, tdd=%d)\n", cap5G ? cap5G : "", cap_fdd5G, cap_tdd5G);
    }

    /* 查询4G/5G当前锁定状态 */
    if (execute_at("AT+SPLBAND=0", &result4G) == 0) {
        parse_splband_4g(result4G, &tdd4G, &fdd4G);
        printf("4G频段查询结果: %s\n", result4G ? result4G : "");
    }
    if (execute_at("AT+SPLBAND=3", &result5G) == 0) {
        parse_splband_5g(result5G, &fdd5G, &tdd5G);
        printf("5G频段查询结果: %s\n", result5G ? result5G : "");
    }

    if (cap4G) g_free(cap4G);
    if (cap5G) g_free(cap5G);
    if (result4G) g_free(result4G);
    if (result5G) g_free(result5G);

    /* 使用JSON Builder构建响应，仅返回基带实际支持的频段 */
    JsonBuilder *j = json_new();
    json_obj_open(j);

    /* 4G TDD */
    json_arr_open(j, "4G_TDD");
    for (int i = 0; band_map[i].name; i++) {
        const BandMapping *bm = &band_map[i];
        if (strcmp(bm->mode, "4G") == 0 && strcmp(bm->type, "TDD") == 0) {
            if (!has_cap4G || (cap_tdd4G == 0 && cap_fdd4G == 0) || (cap_tdd4G & bm->value)) {
                json_arr_obj_open(j);
                json_add_str(j, "name", bm->name);
                json_add_str(j, "label", bm->label);
                json_add_bool(j, "locked", (tdd4G & bm->value) != 0);
                json_obj_close(j);
            }
        }
    }
    json_arr_close(j);

    /* 4G FDD */
    json_arr_open(j, "4G_FDD");
    for (int i = 0; band_map[i].name; i++) {
        const BandMapping *bm = &band_map[i];
        if (strcmp(bm->mode, "4G") == 0 && strcmp(bm->type, "FDD") == 0) {
            if (!has_cap4G || (cap_tdd4G == 0 && cap_fdd4G == 0) || (cap_fdd4G & bm->value)) {
                json_arr_obj_open(j);
                json_add_str(j, "name", bm->name);
                json_add_str(j, "label", bm->label);
                json_add_bool(j, "locked", (fdd4G & bm->value) != 0);
                json_obj_close(j);
            }
        }
    }
    json_arr_close(j);

    /* 5G */
    json_arr_open(j, "5G");
    for (int i = 0; band_map[i].name; i++) {
        const BandMapping *bm = &band_map[i];
        if (strcmp(bm->mode, "5G") == 0) {
            int supported = 1;
            int locked = 0;
            if (has_cap5G && (cap_fdd5G != 0 || cap_tdd5G != 0)) {
                supported = (strcmp(bm->type, "FDD") == 0)
                    ? ((cap_fdd5G & bm->value) != 0)
                    : ((cap_tdd5G & bm->value) != 0);
            }
            if (supported) {
                if (fdd5G == 0 && tdd5G == 0) {
                    /* SRB877-CB 下 AT+SPLBAND=3 返回 0,0,0,0 代表未锁定/允许全部支持频段 */
                    locked = 1;
                } else {
                    locked = (strcmp(bm->type, "FDD") == 0)
                        ? ((fdd5G & bm->value) != 0)
                        : ((tdd5G & bm->value) != 0);
                }
                json_arr_obj_open(j);
                json_add_str(j, "name", bm->name);
                json_add_str(j, "label", bm->label);
                json_add_bool(j, "locked", locked);
                json_obj_close(j);
            }
        }
    }
    json_arr_close(j);

    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}


/* 查找频段映射 */
static const BandMapping *find_band(const char *name) {
    for (int i = 0; band_map[i].name; i++) {
        if (strcmp(band_map[i].name, name) == 0) {
            return &band_map[i];
        }
    }
    return NULL;
}

/* 从 JSON 数组中提取频段名称 - 使用mongoose JSON API */
static int parse_bands_array(const char *json_str, char bands[][32], int max_bands) {
    int count = 0;
    struct mg_str json = mg_str(json_str);
    
    /* 获取bands数组 */
    struct mg_str bands_arr = mg_json_get_tok(json, "$.bands");
    if (bands_arr.buf == NULL) return 0;
    
    /* 遍历数组元素 */
    struct mg_str key, val;
    size_t ofs = 0;
    while ((ofs = mg_json_next(bands_arr, ofs, &key, &val)) > 0 && count < max_bands) {
        /* val 包含引号，如 "TDD_34" */
        if (val.len > 2 && val.buf[0] == '"') {
            size_t len = val.len - 2;
            if (len < 32) {
                memcpy(bands[count], val.buf + 1, len);
                bands[count][len] = '\0';
                count++;
            }
        }
    }
    return count;
}

/* POST /api/lock_bands - 复用 C2000-500 官方锁频接口（同步 mgdb + 重启持久化） */
void handle_lock_bands(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_POST(c, hm);

    char bands[32][32] = {{0}};
    int band_count = parse_bands_array(hm->body.buf, bands, 32);

    char lte_list[128] = {0};
    char nr5g_list[128] = {0};
    int lte_count = 0, nr5g_count = 0;

    for (int i = 0; i < band_count; i++) {
        const BandMapping *bm = find_band(bands[i]);
        if (!bm) continue;
        /* 从 label ("B41"/"N78") 提取纯频段数字 */
        const char *num = bm->label + 1;
        if (strcmp(bm->mode, "4G") == 0) {
            size_t cur = strlen(lte_list);
            snprintf(lte_list + cur, sizeof(lte_list) - cur, "%s%s", lte_count > 0 ? "," : "", num);
            lte_count++;
        } else if (strcmp(bm->mode, "5G") == 0) {
            size_t cur = strlen(nr5g_list);
            snprintf(nr5g_list + cur, sizeof(nr5g_list) - cur, "%s%s", nr5g_count > 0 ? "," : "", num);
            nr5g_count++;
        }
    }

    const char *band4g = lte_count > 0 ? "lock" : "unlock";
    const char *band5g = nr5g_count > 0 ? "lock" : "unlock";
    char lock_info[256] = {0};
    if (lte_count > 0 && nr5g_count > 0) {
        snprintf(lock_info, sizeof(lock_info), "lte:%s;nr5g:%s", lte_list, nr5g_list);
    } else if (lte_count > 0) {
        snprintf(lock_info, sizeof(lock_info), "lte:%s", lte_list);
    } else if (nr5g_count > 0) {
        snprintf(lock_info, sizeof(lock_info), "nr5g:%s", nr5g_list);
    }

    char body[384];
    snprintf(body, sizeof(body),
             "{\"mnet_band_lock_type\":\"%s,%s\",\"mnet_band_lock_info\":\"%s\"}",
             band4g, band5g, lock_info);

    char output[512];
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST",
                    "http://127.0.0.1/action/mnet_set_band_lock_switch",
                    "-H", "Content-Type: application/json",
                    "-d", body, NULL) != 0) {
        HTTP_ERROR(c, 500, "调用官方锁频接口失败");
        return;
    }

    if (strstr(output, "\"retcode\":0") == NULL && strstr(output, "\"retcode\": 0") == NULL) {
        HTTP_ERROR(c, 500, "官方锁频接口返回失败");
        return;
    }

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_bool(j, "success", 1);
    json_add_str(j, "message", "频段锁定成功");
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}


/* POST /api/unlock_bands - 复用 C2000-500 官方解锁接口（同步 mgdb + 重启持久化） */
void handle_unlock_bands(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_POST(c, hm);

    char output[512];
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST",
                    "http://127.0.0.1/action/mnet_set_band_lock_switch",
                    "-H", "Content-Type: application/json",
                    "-d", "{\"mnet_band_lock_type\":\"unlock,unlock\",\"mnet_band_lock_info\":\"\"}",
                    NULL) != 0) {
        HTTP_ERROR(c, 500, "调用官方解锁接口失败");
        return;
    }

    if (strstr(output, "\"retcode\":0") == NULL && strstr(output, "\"retcode\": 0") == NULL) {
        HTTP_ERROR(c, 500, "官方解锁接口返回失败");
        return;
    }

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_bool(j, "success", 1);
    json_add_str(j, "message", "频段解锁成功");
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}

/* 解析小区数据 (复用 handlers.c 中的函数) */
extern int parse_cell_to_vec(const char *input, char data[64][16][32]);

/**
 * 根据 NR ARFCN 推算 5G 频段
 * 参考 3GPP TS 38.104
 * @param arfcn NR 绝对频点号
 * @return 频段号字符串（不含N前缀），如 "41", "78"，未知返回空字符串
 */
static const char* arfcn_to_nr_band(int arfcn) {
    if (arfcn >= 422000 && arfcn <= 434000) return "1";   /* N1 (2100 MHz FDD) */
    if (arfcn >= 361000 && arfcn <= 376000) return "3";   /* N3 (1800 MHz FDD) */
    if (arfcn >= 185000 && arfcn <= 192000) return "8";   /* N8 (900 MHz FDD) */
    if (arfcn >= 151600 && arfcn <= 160600) return "28";  /* N28 (700 MHz FDD) */
    if (arfcn >= 499200 && arfcn <= 537999) return "41";  /* N41 (2600 MHz TDD) */
    if (arfcn >= 620000 && arfcn <= 680000) return "78";  /* N77/N78 (3700 MHz TDD) */
    if (arfcn >= 693334 && arfcn <= 733333) return "79";  /* N79 (4700 MHz TDD) */
    return "";
}

/**
 * 根据 LTE EARFCN 推算 4G 频段
 * 参考 3GPP TS 36.101
 * @param earfcn LTE 绝对频点号
 * @return 频段号字符串（不含B前缀），如 "3", "41"，未知返回空字符串
 */
static const char* earfcn_to_lte_band(int earfcn) {
    if (earfcn >= 0 && earfcn <= 599) return "1";         /* B1 (2100 MHz FDD) */
    if (earfcn >= 1200 && earfcn <= 1949) return "3";     /* B3 (1800 MHz FDD) */
    if (earfcn >= 2400 && earfcn <= 2649) return "5";     /* B5 (850 MHz FDD) */
    if (earfcn >= 2750 && earfcn <= 3449) return "7";     /* B7 (2600 MHz FDD) */
    if (earfcn >= 3450 && earfcn <= 3799) return "8";     /* B8 (900 MHz FDD) */
    if (earfcn >= 6150 && earfcn <= 6449) return "20";    /* B20 (800 MHz FDD) */
    if (earfcn >= 9210 && earfcn <= 9659) return "28";    /* B28 (700 MHz FDD) */
    if (earfcn >= 37750 && earfcn <= 38249) return "38";  /* B38 (2600 MHz TDD) */
    if (earfcn >= 38250 && earfcn <= 38649) return "39";  /* B39 (1900 MHz TDD) */
    if (earfcn >= 38650 && earfcn <= 39649) return "40";  /* B40 (2300 MHz TDD) */
    if (earfcn >= 39650 && earfcn <= 41589) return "41";  /* B41 (2500 MHz TDD) */
    return "";
}

/**
 * 判断当前网络是否为 5G
 * 通过 D-Bus 查询 oFono NetworkMonitor 获取网络类型
 * @return 1=5G, 0=4G/其他
 */
static int is_5g_network(void) {
    char tech[32] = {0};
    
    /* 使用 C 原生 D-Bus 调用获取网络类型 */
    if (ofono_get_serving_cell_tech(tech, sizeof(tech)) != 0) {
        printf("D-Bus 查询网络类型失败，默认使用 4G\n");
        return 0;
    }

    /* 判断网络类型 - 检查是否为 "nr" */
    if (strcmp(tech, "nr") == 0) {
        return 1; /* 5G */
    }
    
    return 0; /* 4G 或其他 */
}

/* 辅助函数：添加小区对象到JSON Builder */
static void add_cell_to_json(JsonBuilder *j, const char *rat, const char *band_prefix, 
                              const char *band, int arfcn, int pci,
                              double rsrp, double rsrq, double sinr, int is_serving) {
    char band_str[32];
    snprintf(band_str, sizeof(band_str), "%s%s", band_prefix, band);
    
    json_arr_obj_open(j);
    json_add_str(j, "rat", rat);
    json_add_str(j, "band", band_str);
    json_add_int(j, "arfcn", arfcn);
    json_add_int(j, "pci", pci);
    json_add_double(j, "rsrp", rsrp);
    json_add_double(j, "rsrq", rsrq);
    json_add_double(j, "sinr", sinr);
    json_add_bool(j, "isServing", is_serving);
    json_obj_close(j);
}

/* GET /api/cells - 获取小区信息 */
void handle_get_cells(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_GET(c, hm);

    printf("开始获取小区信息...\n");
    char *result = NULL;
    
    /* 通过 D-Bus 判断网络类型 (与 Go 版本一致) */
    int is_5g = is_5g_network();
    printf("检测到%s网络\n", is_5g ? "5G" : "4G");

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_int(j, "Code", 0);
    json_add_str(j, "Error", "");
    json_arr_open(j, "Data");
    
    int cell_count = 0;

    if (is_5g) {
        /* 5G 主小区 */
        if (execute_at("AT+SPENGMD=0,14,1", &result) == 0 && result) {
            char data[64][16][32] = {{{0}}};
            int rows = parse_cell_to_vec(result, data);
            if (rows > 15) {
                add_cell_to_json(j, "5G", "N", data[0][0],
                    atoi(data[1][0]), atoi(data[2][0]),
                    atof(data[3][0]) / 100.0, atof(data[4][0]) / 100.0,
                    atof(data[15][0]) / 100.0, 1);
                cell_count++;
            }
            g_free(result);
            result = NULL;
        }

        /* 5G 邻小区 */
        if (execute_at("AT+SPENGMD=0,14,2", &result) == 0 && result) {
            char data[64][16][32] = {{{0}}};
            int rows = parse_cell_to_vec(result, data);
            if (rows > 5) {
                int col_count = 0;
                for (int i = 0; i < 16 && data[0][i][0]; i++) col_count++;
                for (int i = 0; i < col_count; i++) {
                    int arfcn = atoi(data[1][i]);
                    int pci = atoi(data[2][i]);
                    if (arfcn == 0 || pci == 0) continue;
                    
                    /* 频段处理：如果为空或"0"，通过 ARFCN 推算 */
                    const char *band_str = data[0][i];
                    if (strlen(band_str) == 0 || strcmp(band_str, "0") == 0) {
                        band_str = arfcn_to_nr_band(arfcn);
                    }
                    
                    add_cell_to_json(j, "5G", "N", band_str,
                        arfcn, pci,
                        atof(data[3][i]) / 100.0, atof(data[4][i]) / 100.0,
                        atof(data[5][i]) / 100.0, 0);
                    cell_count++;
                }
            }
            g_free(result);
        }
    } else {
        /* 4G 主小区 */
        if (execute_at("AT+SPENGMD=0,6,0", &result) == 0 && result) {
            char data[64][16][32] = {{{0}}};
            int rows = parse_cell_to_vec(result, data);
            if (rows > 33) {
                add_cell_to_json(j, "4G", "B", data[0][0],
                    atoi(data[1][0]), atoi(data[2][0]),
                    atof(data[3][0]) / 100.0, atof(data[4][0]) / 100.0,
                    atof(data[33][0]) / 100.0, 1);
                cell_count++;
            }
            g_free(result);
            result = NULL;
        }

        /* 4G 邻小区 */
        if (execute_at("AT+SPENGMD=0,6,6", &result) == 0 && result) {
            char data[64][16][32] = {{{0}}};
            int rows = parse_cell_to_vec(result, data);
            for (int i = 0; i < rows; i++) {
                int arfcn = atoi(data[i][0]);
                int pci = atoi(data[i][1]);
                if (arfcn == 0 || pci == 0) continue;
                
                /* 频段处理：如果为空或"0"，通过 EARFCN 推算 */
                const char *band = data[i][12];
                if (strlen(band) == 0 || strcmp(band, "0") == 0) {
                    band = earfcn_to_lte_band(arfcn);
                    if (strlen(band) == 0) band = "0";  /* 未知频段默认显示0 */
                }
                
                add_cell_to_json(j, "4G", "B", band,
                    arfcn, pci,
                    atof(data[i][2]) / 100.0, atof(data[i][3]) / 100.0,
                    atof(data[i][6]) / 100.0, 0);
                cell_count++;
            }
            g_free(result);
        }
    }

    json_arr_close(j);
    json_obj_close(j);
    printf("小区信息获取完成，共 %d 个小区\n", cell_count);

    HTTP_OK_FREE(c, json_finish(j));
}


static int is_digits_only(const char *s) {
    if (!s || !*s) return 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    return 1;
}

/* POST /api/lock_cell - 复用 C2000-500 官方锁小区接口 */
void handle_lock_cell(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_POST(c, hm);

    char technology[32] = {0}, arfcn[32] = {0}, pci[32] = {0}, band_in[16] = {0};

    char *tech_str = mg_json_get_str(hm->body, "$.technology");
    char *arfcn_str = mg_json_get_str(hm->body, "$.arfcn");
    char *pci_str = mg_json_get_str(hm->body, "$.pci");
    char *band_str = mg_json_get_str(hm->body, "$.band");

    if (tech_str) { strncpy(technology, tech_str, sizeof(technology) - 1); free(tech_str); }
    if (arfcn_str) { strncpy(arfcn, arfcn_str, sizeof(arfcn) - 1); free(arfcn_str); }
    if (pci_str) { strncpy(pci, pci_str, sizeof(pci) - 1); free(pci_str); }
    if (band_str) { strncpy(band_in, band_str, sizeof(band_in) - 1); free(band_str); }

    if (!is_digits_only(arfcn) || !is_digits_only(pci)) {
        HTTP_ERROR(c, 400, "ARFCN 和 PCI 必须为纯数字");
        return;
    }

    int is_5g = (strstr(technology, "5G") || strstr(technology, "NR") ||
                 strstr(technology, "5g") || strstr(technology, "nr")) ? 1 : 0;

    char body[256];
    if (is_5g) {
        const char *nr_band = arfcn_to_nr_band(atoi(arfcn));
        if (nr_band[0] == '\0' && band_in[0] != '\0') {
            nr_band = (band_in[0] == 'N' || band_in[0] == 'n') ? band_in + 1 : band_in;
        }
        if (!is_digits_only(nr_band)) {
            HTTP_ERROR(c, 400, "无法从 ARFCN 推算有效的 5G 频段号");
            return;
        }
        int b = atoi(nr_band);
        const char *scs = (b == 41 || b == 77 || b == 78 || b == 79) ? "30" : "15";
        snprintf(body, sizeof(body),
                 "{\"mnet_cell_lock_rat\":\"4\",\"mnet_cell_lock_arfcn\":\"%s\","
                 "\"mnet_cell_lock_scs\":\"%s\",\"mnet_cell_lock_pci\":\"%s\","
                 "\"mnet_cell_lock_band\":\"%s\",\"mnet_cell_lock_type\":\"1\"}",
                 arfcn, scs, pci, nr_band);
    } else {
        snprintf(body, sizeof(body),
                 "{\"mnet_cell_lock_rat\":\"3\",\"mnet_cell_lock_arfcn\":\"%s\","
                 "\"mnet_cell_lock_pci\":\"%s\",\"mnet_cell_lock_type\":\"1\"}",
                 arfcn, pci);
    }

    char output[512];
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST",
                    "http://127.0.0.1/action/mnet_set_celllock_switch",
                    "-H", "Content-Type: application/json",
                    "-d", body, NULL) != 0 ||
        (strstr(output, "\"retcode\":0") == NULL && strstr(output, "\"retcode\": 0") == NULL)) {
        HTTP_ERROR(c, 500, "官方锁小区接口返回失败");
        return;
    }

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_int(j, "Code", 0);
    json_add_str(j, "Error", "");
    json_key_obj_open(j, "Data");
    json_add_bool(j, "success", 1);
    json_add_str(j, "message", "小区锁定已保存，重启设备后生效");
    json_obj_close(j);
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}

/* POST /api/unlock_cell - 复用 C2000-500 官方解锁小区接口 */
void handle_unlock_cell(struct mg_connection *c, struct mg_http_message *hm) {
    HTTP_CHECK_POST(c, hm);

    char output[512];
    if (run_command(output, sizeof(output),
                    "curl", "-sS", "-m", "15", "-X", "POST",
                    "http://127.0.0.1/action/mnet_set_celllock_switch",
                    "-H", "Content-Type: application/json",
                    "-d", "{\"mnet_cell_lock_rat\":\"0\",\"mnet_cell_lock_type\":\"1\"}",
                    NULL) != 0 ||
        (strstr(output, "\"retcode\":0") == NULL && strstr(output, "\"retcode\": 0") == NULL)) {
        HTTP_ERROR(c, 500, "官方解锁小区接口返回失败");
        return;
    }

    JsonBuilder *j = json_new();
    json_obj_open(j);
    json_add_int(j, "Code", 0);
    json_add_str(j, "Error", "");
    json_key_obj_open(j, "Data");
    json_add_bool(j, "success", 1);
    json_add_str(j, "message", "小区解锁已保存，重启设备后生效");
    json_obj_close(j);
    json_obj_close(j);
    HTTP_OK_FREE(c, json_finish(j));
}
