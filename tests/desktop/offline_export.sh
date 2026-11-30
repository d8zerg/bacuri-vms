#!/usr/bin/env bash
set -euo pipefail
image=$(docker compose config --images desktop)
report=$(mktemp -d "$PWD/build/desktop/offline-export-XXXXXXXX")
inside="/workspace/${report#"$PWD/"}"
graphics=()
display=(xvfb-run -a)
test_cases=(offlineExport)
case_files=
if [[ $# -gt 0 ]]; then
    case_files="/workspace/${1#"$PWD/"}"
    test_cases+=(offlineInvestigation)
fi
if [[ ${BACURI_COMMISSION_DISPLAY:-virtual} == workstation ]]; then
    graphics=(-e DISPLAY -e XAUTHORITY=/run/xauth -v "$XAUTHORITY:/run/xauth:ro" -v /tmp/.X11-unix:/tmp/.X11-unix:ro)
    if [[ -d /dev/dri ]]; then
        graphics+=(--device /dev/dri)
        for node in /dev/dri/*; do [[ ! -c $node ]] || graphics+=(--group-add "$(stat -c %g "$node")"); done
    fi
    if command -v nvidia-smi >/dev/null && nvidia-smi -L >/dev/null; then
        graphics+=(--gpus all -e NVIDIA_DRIVER_CAPABILITIES=graphics,video,compute,utility
            -e __NV_PRIME_RENDER_OFFLOAD=1 -e __GLX_VENDOR_LIBRARY_NAME=nvidia)
    fi
    display=()
fi
echo "Offline export report $report"
docker run --rm --network none --user "$(id -u):$(id -g)" "${graphics[@]}" \
    -v "$PWD:/workspace" -w /workspace --tmpfs /run/export-test:mode=1777 \
    -e QT_QPA_PLATFORM=xcb -e GST_DEBUG -e BACURI_SHELL_REPORT="$inside" -e BACURI_OFFLINE_EXPORT_FILES=/run/export-test/files \
    -e BACURI_CASE_EXPORT_FILES="$case_files" \
    "$image" sh -ec '
        runtime=$(mktemp -d /run/export-test/runtime.XXXXXX)
        export XDG_RUNTIME_DIR="$runtime" XDG_CONFIG_HOME="$runtime/config" TMPDIR="$runtime"
        if ! getent passwd "$(id -u)" >/dev/null; then
            export NSS_WRAPPER_PASSWD="$runtime/passwd" NSS_WRAPPER_GROUP="$runtime/group"
            cat /etc/passwd > "$NSS_WRAPPER_PASSWD"
            printf "workstation:x:%s:%s:Workstation:%s:/bin/sh\n" "$(id -u)" "$(id -g)" "$runtime" >> "$NSS_WRAPPER_PASSWD"
            cat /etc/group > "$NSS_WRAPPER_GROUP"
            export LD_PRELOAD=libnss_wrapper.so
        fi
        mkdir -p "$BACURI_OFFLINE_EXPORT_FILES"
        python3 tests/desktop/offline_export.py "$BACURI_OFFLINE_EXPORT_FILES" /workspace/build/desktop/gcc/bacuri-vms-verify-export
        if [ -n "$BACURI_CASE_EXPORT_FILES" ]; then
            python3 tests/archive/verify_export.py desktop/gcc "$BACURI_CASE_EXPORT_FILES" investigations
            export PULSE_RUNTIME_PATH="$runtime/pulse" PULSE_STATE_PATH="$runtime/pulse"
            export PULSE_SERVER="unix:$runtime/pulse/native"
            mkdir -p "$PULSE_RUNTIME_PATH"
            pulseaudio -n --daemonize --exit-idle-time=-1 --log-target="file:$runtime/pulse.log" \
                -L "module-native-protocol-unix socket=$runtime/pulse/native auth-anonymous=1" -L "module-null-sink sink_name=offline"
        fi
        exec dbus-run-session -- "$@"
    ' sh "${display[@]}" build/desktop/gcc/bacuri-vms-client-shell-tests "${test_cases[@]}"
