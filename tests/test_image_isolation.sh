#!/bin/sh
set -eu

if [ "${1:-}" != "--inside" ]; then
    mode=${1:-normal}
    test_dir=$(mktemp -d)
    cleanup_directory() {
        attempts=0
        while ! rm -rf -- "$test_dir" 2>/dev/null; do
            attempts=$((attempts + 1))
            if [ "$attempts" -ge 100 ]; then
                printf 'No se pudo limpiar el directorio de prueba: %s\n' "$test_dir" >&2
                return 1
            fi
        done
    }
    trap cleanup_directory EXIT
    mkdir "$test_dir/runtime" "$test_dir/config" "$test_dir/state" "$test_dir/cache"
    chmod 700 "$test_dir/runtime"
    export XDG_RUNTIME_DIR="$test_dir/runtime" XDG_CONFIG_HOME="$test_dir/config"
    export XDG_STATE_HOME="$test_dir/state" XDG_CACHE_HOME="$test_dir/cache"
    export GTK_A11Y=none GIO_USE_VFS=local
    export NIEVES_IMAGE_TEST_RUN="$test_dir"
    dbus-run-session -- sh "$0" --inside "$mode"
    exit $?
fi

mode=$2
existing=
owned_processes() {
    for process in /proc/[0-9]*; do
        [ -r "$process/comm" ] && [ -r "$process/environ" ] || continue
        name=$(cat "$process/comm" 2>/dev/null) || continue
        case "$name" in nieves-terminal|nieves-shell) ;; *) continue ;; esac
        if tr '\000' '\n' < "$process/environ" 2>/dev/null | grep -Fxq "NIEVES_IMAGE_TEST_RUN=$1"; then
            printf '%s\n' "${process#/proc/}"
        fi
    done
}
cleanup() {
    if [ -n "$existing" ]; then
        kill "$existing" 2>/dev/null || true
        wait "$existing" 2>/dev/null || true
    fi
    for process in $(owned_processes "$NIEVES_IMAGE_TEST_RUN") $(owned_processes "$NIEVES_IMAGE_TEST_RUN-existing"); do
        kill "$process" 2>/dev/null || true
    done
}
trap cleanup EXIT
if [ -n "$(owned_processes "$NIEVES_IMAGE_TEST_RUN")" ]; then
    printf '%s\n' 'Hay procesos Nieves previos pertenecientes a esta prueba' >&2
    exit 1
fi
if [ "$mode" = existing ] || [ "$mode" = reload-existing ]; then
    NIEVES_IMAGE_TEST_RUN="$NIEVES_IMAGE_TEST_RUN-existing" ./build/nieves-terminal >/dev/null 2>&1 &
    existing=$!
    gdbus wait --session --timeout=20 dev.nieves.terminal
    if ! owned_processes "$NIEVES_IMAGE_TEST_RUN-existing" | grep -Fxq "$existing"; then
        printf '%s\n' 'No se pudo identificar la instancia de prueba' >&2
        exit 1
    fi
fi
status=0
if [ "$mode" = reload-existing ]; then
    NIEVES_TEST_RELOAD_ONLY=1 ./build/test-image-overlay || status=$?
else
    ./build/test-image-overlay || status=$?
fi
if [ -n "$existing" ]; then
    if ! kill -0 "$existing" 2>/dev/null; then
        printf '%s\n' 'La instancia existente terminó durante la prueba' >&2
        status=1
    fi
fi
if [ -n "$existing" ]; then
    kill "$existing" 2>/dev/null || true
    wait "$existing" 2>/dev/null || true
    existing=
fi
remaining="$(owned_processes "$NIEVES_IMAGE_TEST_RUN")$(owned_processes "$NIEVES_IMAGE_TEST_RUN-existing")"
if [ -n "$remaining" ]; then
    printf 'Procesos Nieves del test sin cerrar: %s\n' "$remaining" >&2
    status=1
fi
exit "$status"