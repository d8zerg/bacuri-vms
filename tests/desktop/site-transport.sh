#!/usr/bin/env bash
# Exercise the normal desktop window against a running site with a recorded point.
set -euo pipefail
point=${1:?Supply the observation point UUID}
start=${2:?Supply a UTC position with a recording}
out=$(mktemp -d "$PWD/build/desktop/site-transport-XXXXXXXX")
core() { docker compose exec -T core /opt/bacuri/bacuri-vms-core "$@"; }
sql() { docker compose exec -T postgres psql -XAtq -v ON_ERROR_STOP=1 -U bacuri -d bacuri_vms -c "$1"; }
client_compose=(docker compose)
if [[ -n ${BACURI_CLIENT_PROJECT:-} ]]; then client_compose+=(-p "$BACURI_CLIENT_PROJECT"); fi
browser_image=$("${client_compose[@]}" config --images ui-kit-check)
user=transport-$(cat /proc/sys/kernel/random/uuid)
password=$(cat /proc/sys/kernel/random/uuid)
client_name=bacuri-desktop-$user
cleanup() {
    docker rm -f "$client_name" >/dev/null 2>&1 || :
    core revoke-point "$user" "$point" >/dev/null
    rm -f "$out/url"
}
printf '%s\n' "$password" | core create-user "$user" operator >/dev/null
core grant-point "$user" "$point"
trap cleanup EXIT
. tests/desktop/running-site.sh
inside=/workspace/${out#"$PWD/"}
echo "Desktop transport report: $out"
"${client_compose[@]}" run --name "$client_name" --rm --no-deps -T --user "$(id -u):$(id -g)" \
    -e __NV_PRIME_RENDER_OFFLOAD -e __GLX_VENDOR_LIBRARY_NAME \
    -e BACURI_TEST_SITE="$site_origin" -e BACURI_TEST_CA="$inside/site.crt" \
    -e BACURI_SIGNIN_URL_FILE="$inside/url" -e BACURI_SHELL_REPORT="$inside" -e BACURI_COMMAND_FILES="$inside" \
    -e BACURI_TRANSPORT_POINT="$point" -e BACURI_TRANSPORT_START="$start" \
    "${BACURI_WORKSTATION_SERVICE:-desktop-workstation}" build/desktop/gcc/bacuri-vms-client-shell-tests archiveTransport \
    >"$out/window.log" 2>&1 &
client=$!
PASSWORD="$password" site_container --rm --network host --user "$(id -u):$(id -g)" -v "$out:/out" \
    -v "$PWD/tests/desktop/browser.mjs:/workspace/web/client/desktop-browser.mjs:ro" \
    -e URL_FILE=/out/url -e USERNAME="$user" -e PASSWORD -e ACTION=allow "$browser_image" node desktop-browser.mjs
for i in $(seq 240); do
    [[ ! -f $out/paused ]] || break
    kill -0 "$client" 2>/dev/null || { cat "$out/window.log"; exit 1; }
    sleep 0.25
done
test -f "$out/paused"
# Check the actual desktop session while its client is still polling the session, points and manifest.
session="from bacuri_access.browser_sessions s join bacuri_access.local_users u on u.user_id=s.user_id where u.username='$user' and s.client='desktop'"
owner=$(sql "select s.token_hash $session")
before=$(sql "select s.last_active $session")
sleep 4
test -n "$before"
test "$before" = "$(sql "select s.last_active $session")"
core revoke-point "$user" "$point"
wait "$client"
test -n "$owner"
test "$(sql "select count(*) from bacuri_media_sessions.media_sessions where browser='$owner' and not closed and expires_at>now()")" = 0
cat "$out/window.log"
echo "Passive reads preserved the idle deadline, revocation cleared the frame and all media sessions closed."
