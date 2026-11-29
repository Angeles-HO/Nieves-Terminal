#!/bin/sh
set -eu

if [ "${1:-}" != "--inside" ]; then
    app=$1
    export XDG_DATA_DIRS=/nonexistent GTK_USE_PORTAL=0 GIO_USE_VFS=local GSETTINGS_BACKEND=memory NO_AT_BRIDGE=1 GTK_A11Y=none
    exec xvfb-run -a dbus-run-session -- sh "$0" --inside "$app"
fi

app=$2
test_dir=$(mktemp -d)
export XDG_CONFIG_HOME="$test_dir/config" XDG_STATE_HOME="$test_dir/state"
"$app" >/dev/null 2>&1 &
primary=$!
independent=
cleanup() {
    kill "$primary" ${independent:+"$independent"} 2>/dev/null || true
    wait "$primary" 2>/dev/null || true
    if [ -n "$independent" ]; then wait "$independent" 2>/dev/null || true; fi
    rm -rf -- "$test_dir"
}
trap cleanup EXIT
gdbus wait --session --timeout=20 dev.nieves.terminal
"$app"
"$app" --tab=/tmp
if "$app" --tab "$test_dir/nonexistent" >/dev/null 2>&1; then
    printf '%s\n' 'Una ruta de pestaña inválida fue aceptada' >&2
    exit 1
fi
"$app" --new-instance >/dev/null 2>&1 &
independent=$!
for attempt in $(seq 1 800); do
    primary_count=$(pgrep -P "$primary" -c nieves-shell || true)
    independent_count=$(pgrep -P "$independent" -c nieves-shell || true)
    if [ "${primary_count:-0}" -ge 3 ] && [ "${independent_count:-0}" -ge 1 ]; then
        printf '%s\n' 'Instancia única, pestaña e instancia independiente: OK'
        exit 0
    fi
done
printf '%s\n' 'No aparecieron las shells esperadas' >&2
exit 1