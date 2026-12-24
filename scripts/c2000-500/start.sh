#!/bin/sh
APP_DIR="/mnt/userdata/udx710-tools"
LOG_FILE="/mnt/userdata/udx710-tools/server.log"
CLEAN_LOG="/mnt/userdata/udx710-tools/clean.log"
PID_FILE="/var/run/udx710-tools.pid"
CLEAN_PID_FILE="/var/run/udx710-tools-clean.pid"

if [ ! -x "$APP_DIR/server" ]; then
    exit 0
fi

# 无线驱动省电标记存在时，开机自动卸载 SDIO 无线驱动 (aic8800_fdrv)
if [ -f "$APP_DIR/sdio_wifi_disabled" ]; then
    rmmod aic8800_fdrv 2>/dev/null || true
fi

# 定时清理 /var/volatile (tmpfs) 超大普通日志文件，避免长期运行写满内存
start_volatile_cleaner() {
    if [ -f "$CLEAN_PID_FILE" ] && kill -0 "$(cat "$CLEAN_PID_FILE")" 2>/dev/null; then
        return 0
    fi
    (
        while true; do
            sleep 21600
            PCT=$(df /var/volatile 2>/dev/null | awk 'NR==2{gsub(/%/,"",$5); print $5}')
            if [ -n "$PCT" ] && [ "$PCT" -ge 50 ] 2>/dev/null; then
                COUNT=0
                for f in $(find /var/volatile/log /var/volatile/tmp -type f -size +2048k \
                    ! -name '*.pid' ! -name '*.lock' ! -name '*.conf' ! -name '*.db' ! -name '*.sqlite*' 2>/dev/null); do
                    if : > "$f" 2>/dev/null; then
                        COUNT=$((COUNT + 1))
                    fi
                done
                AFTER=$(df /var/volatile 2>/dev/null | awk 'NR==2{print $5}')
                echo "$(date '+%Y-%m-%d %H:%M:%S') volatile ${PCT}%->${AFTER} truncated=${COUNT}" >> "$CLEAN_LOG"
                if [ -f "$CLEAN_LOG" ] && [ "$(wc -l < "$CLEAN_LOG")" -gt 50 ]; then
                    tail -n 50 "$CLEAN_LOG" > "${CLEAN_LOG}.tmp" && mv -f "${CLEAN_LOG}.tmp" "$CLEAN_LOG"
                fi
            fi
        done
    ) &
    echo $! > "$CLEAN_PID_FILE"
}

start_volatile_cleaner

if pidof server >/dev/null 2>&1; then
    exit 0
fi

(
    i=0
    while [ $i -lt 15 ]; do
        if pidof ofonod >/dev/null 2>&1 && pidof dbus-daemon >/dev/null 2>&1; then
            break
        fi
        sleep 2
        i=$((i + 1))
    done
    cd "$APP_DIR" || exit 1
    nohup ./server > "$LOG_FILE" 2>&1 < /dev/null &
    echo $! > "$PID_FILE"
) &
