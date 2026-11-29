# Read the running site's public address and trust material for host-network test clients.
site_origin=$(docker compose exec -T core printenv BACURI_ORIGIN)
docker compose exec -T core sh -ec 'if [ -f /site-tls/site-ca.crt ]; then cat /site-tls/site-ca.crt; else cat "$BACURI_TLS_CERT"; fi' > "$out/site.crt"
browser_host=$(docker compose exec -T core printenv BACURI_BROWSER_HOST || :)
site_host=$(python3 -c 'import sys,urllib.parse; print(urllib.parse.urlsplit(sys.argv[1]).hostname)' "$site_origin")
browser_origin=$site_origin
if [ -n "$browser_host" ] && [ "$site_host" != "$browser_host" ]; then
    port=$(python3 -c 'import sys,urllib.parse; print(urllib.parse.urlsplit(sys.argv[1]).port or 443)' "$site_origin")
    browser_origin="https://$browser_host:$port"
fi

site_container() {
    if [ -n "$browser_host" ] && [ "$browser_host" != "$site_host" ]; then
        set -- --add-host "$browser_host:$site_host" "$@"
    fi
    docker run "$@"
}
