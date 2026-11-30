#!/usr/bin/env bash
# Run the desktop, the browser and the recorder against a disposable camera registry.
set -euo pipefail
report=$(mktemp -d "$PWD/build/desktop/commissioning-XXXXXXXX")
runtime=$(mktemp -d)
project="bacuri-commission-${report##*-}"
project=${project,,}
server="$project-backend"
client="$project-window"
desktop_image=$(docker compose config --images desktop)
export BACURI_POSTGRES_IMAGE=$(docker compose config --images postgres)
export BACURI_DEV_IMAGE=$(docker compose config --images dev)
compose=(docker compose --profile playback-test --profile tools -p "$project")
scenario=desktop-commissioning
test_case=cameraCommissioning
server_args=()
client_args=()
services=(postgres playback-chrome)
if [[ ${1:-} == administration ]]; then
    scenario=desktop-administration
    test_case=siteAdministration
    export BACURI_ACCESS_STAND="$runtime" BACURI_TEST_IDP_PASSWORD
    export BACURI_CAMERA_IMAGE=$(docker compose config --images rtsp-camera)
    BACURI_TEST_IDP_PASSWORD=$(cat /proc/sys/kernel/random/uuid)
    compose+=(-f compose.yaml -f tests/desktop/administration.compose.yaml)
    if [[ ${BACURI_COMMISSION_DISPLAY:-virtual} == workstation ]] && command -v nvidia-smi >/dev/null && nvidia-smi -L >/dev/null; then
        compose+=(-f compose.acceleration-nvidia.yaml)
        touch "$runtime/expect-gpu"
    fi
    services+=(keycloak)
    server_args=(-e BACURI_TEST_IDP_PASSWORD -e BACURI_OIDC_CA_FILE=/run/commission/keycloak/tls.crt)
elif [[ ${1:-} == export ]]; then
    scenario=desktop-export
    test_case=exportEpisode
    services=(postgres)
    client_args=(--tmpfs /run/limited-export:size=1m,mode=1777 -e BACURI_EXPORT_DIRECTORY=/run/commission/downloads)
elif [[ ${1:-} == video-rules ]]; then
    scenario=desktop-video-rules
    test_case=videoRules
    services=(postgres)
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == sync-archive ]]; then
    scenario=desktop-sync-archive
    test_case=fourCameraArchive
    services=(postgres)
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == task ]]; then
    scenario=desktop-task
    test_case=alertTaskMode
    services=(postgres)
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == missed ]]; then
    scenario=desktop-missed
    test_case=missedEvents
    services=(postgres)
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == shift ]]; then
    scenario=desktop-shift
    test_case=shiftRecovery
    services=(postgres)
elif [[ ${1:-} == cases ]]; then
    scenario=desktop-cases
    test_case=investigationCases
    services=(postgres)
    client_args=(-e BACURI_EXPORT_DIRECTORY=/run/commission)
elif [[ ${1:-} == map-management ]]; then
    scenario=desktop-map-management
    test_case=manageMaps
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == maps ]]; then
    scenario=desktop-maps
    test_case=mapEvents
    services=(postgres)
    compose+=(-f compose.yaml -f tests/desktop/maps.compose.yaml)
elif [[ ${1:-} == alerts ]]; then
    scenario=desktop-alerts
    test_case=alertHandling
elif [[ ${1:-} == fleet ]]; then
    scenario=desktop-fleet
    test_case=cameraFleet
elif [[ ${1:-} == ptz ]]; then
    scenario=desktop-ptz
    test_case=workstationPtz
    services=(postgres)
    server_args=(-e BACURI_PTZ_HOST -e BACURI_PTZ_ALLOW_RTSP
        -v "${BACURI_PTZ_CA:?Supply the development camera CA}:/run/camera-ca:ro"
        -v "${BACURI_PTZ_ACCOUNT:?Supply the development camera account JSON}:/run/camera-account:ro")
fi
cleanup() {
    docker rm -f "$client" "$server" >/dev/null 2>&1 || :
    "${compose[@]}" down --volumes --timeout 3 > "$report/cleanup.log" 2>&1
    rm -r -- "$runtime"
}
trap cleanup EXIT
echo "Commissioning report $report"
if [[ $scenario == desktop-administration ]]; then
    "${compose[@]}" run --rm --no-deps -T -v "$runtime:/stand" --user "$(id -u):$(id -g)" -e BACURI_TEST_IDP_PASSWORD dev python3 tests/access/realm.py
fi
"${compose[@]}" up -d --wait "${services[@]}" > "$report/start.log" 2>&1
inside=/workspace/${report#"$PWD/"}
"${compose[@]}" run -d --no-deps -T --name "$server" -v "$runtime:/run/commission" --user "$(id -u):$(id -g)" \
    -e BACURI_TEST_CAMERA_HOST=localhost -e BACURI_COMMISSION_RUNTIME=/run/commission \
    -e BACURI_WORKSPACE_RESULTS="$inside" -e BACURI_DEVELOPMENT_CAMERA_NETWORK "${server_args[@]}" dev \
    sh tests/check-control.sh gcc-debug "$scenario" >/dev/null
for ((i=0;i<400;i++)); do
    [[ -f $runtime/ready ]] && break
    [[ $(docker inspect -f '{{.State.Running}}' "$server") == true ]] || break
    sleep .25
done
docker logs "$server" > "$report/site.log" 2>&1
test -f "$runtime/ready"
display=(xvfb-run -a)
graphics=()
if [[ ${BACURI_COMMISSION_DISPLAY:-virtual} == workstation ]]; then
    graphics=(-e DISPLAY -e XAUTHORITY=/run/xauth -v "$XAUTHORITY:/run/xauth:ro" -v /tmp/.X11-unix:/tmp/.X11-unix:ro)
    if [[ -d /dev/dri ]]; then
        graphics+=(--device /dev/dri)
        for node in /dev/dri/*; do [[ ! -c $node ]] || graphics+=(--group-add "$(stat -c %g "$node")"); done
    fi
    if command -v nvidia-smi >/dev/null && nvidia-smi -L >/dev/null; then
        graphics+=(--gpus all -e NVIDIA_DRIVER_CAPABILITIES=graphics,video,compute,utility -e __NV_PRIME_RENDER_OFFLOAD=1 -e __GLX_VENDOR_LIBRARY_NAME=nvidia)
    fi
    display=()
fi
transport_point=
if [[ $test_case == workstationPtz ]]; then transport_point=$(cat "$runtime/point"); fi
window_command=(build/desktop/gcc/bacuri-vms-client-shell-tests "$test_case")
if [[ $test_case == shiftRecovery ]]; then
    window_command=(sh -ec '
        BACURI_SHIFT_PHASE=prepare "$@" &
        client_pid=$!
        for i in $(seq 1 600); do
            [ ! -f /run/commission/checkpoint-ready ] || break
            kill -0 "$client_pid" 2>/dev/null || { wait "$client_pid"; exit 1; }
            sleep 0.1
        done
        test -f /run/commission/checkpoint-ready
        kill -KILL "$client_pid"
        wait "$client_pid" || test "$?" = 137
        date +%s%3N > /run/commission/restart-ms
        exec env BACURI_SHIFT_PHASE=restore "$@"
    ' sh "${window_command[@]}")
elif [[ $test_case == manageMaps ]]; then
    window_command=(sh -ec 'BACURI_MAP_PHASE=upload "$@"; exec env BACURI_MAP_PHASE=edit "$@"' sh "${window_command[@]}")
fi
rc=0
docker run --rm --name "$client" --network "container:$server" "${client_args[@]}" --user "$(id -u):$(id -g)" \
    -v "$PWD:/workspace" -v "$runtime:/run/commission" -w /workspace "${graphics[@]}" \
    -e BACURI_TEST_SITE=https://localhost:8443 -e BACURI_TEST_CA=/run/commission/site.crt -e BACURI_COMMAND_FILES=/run/commission -e BACURI_TRANSPORT_POINT="$transport_point" -e BACURI_DEVELOPMENT_CAMERA_NETWORK -e BACURI_COMMISSION_RUNTIME=/run/commission -e BACURI_SHELL_REPORT="$inside" -e BACURI_SIGNIN_URL_FILE=/run/commission/url \
    -e XDG_RUNTIME_DIR=/run/commission -e XDG_CONFIG_HOME=/run/commission/config -e XDG_DATA_HOME=/run/commission/data "$desktop_image" \
    sh -ec '
        if ! getent passwd "$(id -u)" >/dev/null; then
            export NSS_WRAPPER_PASSWD="$XDG_RUNTIME_DIR/passwd" NSS_WRAPPER_GROUP="$XDG_RUNTIME_DIR/group"
            cat /etc/passwd > "$NSS_WRAPPER_PASSWD"
            printf "workstation:x:%s:%s:Workstation:%s:/bin/sh\n" "$(id -u)" "$(id -g)" "$XDG_RUNTIME_DIR" >> "$NSS_WRAPPER_PASSWD"
            cat /etc/group > "$NSS_WRAPPER_GROUP"
            printf "workstation:x:%s:\n" "$(id -g)" >> "$NSS_WRAPPER_GROUP"
            export LD_PRELOAD=libnss_wrapper.so
        fi
        exec dbus-run-session -- "$@"
    ' sh "${display[@]}" "${window_command[@]}" \
    > "$report/window.log" 2>&1 || rc=$?
touch "$runtime/window-finished"
if [[ $rc == 0 || $scenario == desktop-ptz ]]; then
    server_rc=$(docker wait "$server")
    if [[ $rc == 0 ]]; then rc=$server_rc; fi
fi
docker logs "$server" > "$report/site.log" 2>&1
cat "$report/window.log"
exit "$rc"
