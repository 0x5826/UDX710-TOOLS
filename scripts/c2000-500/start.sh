#!/bin/sh
APP_DIR="/mnt/userdata/udx710-tools"
LOG_FILE="/mnt/userdata/udx710-tools/server.log"
PID_FILE="/var/run/udx710-tools.pid"

if [ ! -x "$APP_DIR/server" ]; then
    exit 0
fi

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
