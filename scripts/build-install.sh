#!/usr/bin/env bash

set -euo pipefail

root=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
prefix=${PREFIX:-"$HOME/.local"}
destination="$prefix/lib/nieves-terminal"
launcher="$prefix/bin/nt"
launcher_target=../lib/nieves-terminal/build/nieves-terminal
temporary=
trap 'if [[ -n $temporary ]]; then rm -f -- "$temporary"; fi' EXIT

if [[ $prefix != /* ]]; then
    printf '%s\n' 'PREFIX debe ser una ruta absoluta.' >&2
    exit 1
fi
if [[ -e $launcher || -L $launcher ]]; then
    if [[ ! -L $launcher || $(readlink -- "$launcher") != "$launcher_target" ]]; then
        printf 'No se reemplazará el archivo o enlace existente: %s\n' "$launcher" >&2
        exit 1
    fi
fi

cd "$root"
if [[ -e $prefix/bin/nex || -L $prefix/bin/nex ]]; then
    if [[ $(readlink -- "$prefix/bin/nex") != ../lib/nieves-terminal/modules/fm/fm ]]; then
        printf 'No se reemplazará el lanzador existente: %s/bin/nex\n' "$prefix" >&2
        exit 1
    fi
fi
make -B all
make check

install -d "$destination/build" "$destination/include/imgs" "$destination/lang/en" \
    "$prefix/bin" "$prefix/share/nieves-terminal/pinfo" "$prefix/share/nieves-terminal/todo" "$prefix/share/applications" \
    "$prefix/share/pixmaps" "$prefix/share/icons/hicolor/512x512/apps" "$prefix/share/doc/nieves-terminal"

for executable in nieves-terminal nieves-shell; do
    temporary=$(mktemp "$destination/build/.$executable.XXXXXXXX")
    install -m 755 "build/$executable" "$temporary"
    mv -f -- "$temporary" "$destination/build/$executable"
    temporary=
    cmp "build/$executable" "$destination/build/$executable"
done

if [[ ! -e $destination/theme.conf && ! -L $destination/theme.conf ]]; then
    install -m 644 theme.conf "$destination/theme.conf"
fi
install -m 644 lang/en/*.ini "$destination/lang/en/"
install -m 644 LICENSE "$prefix/share/doc/nieves-terminal/LICENSE"
install -m 644 IMAGE-LICENSE.md "$prefix/share/doc/nieves-terminal/IMAGE-LICENSE.md"
install -m 644 share/nieves-terminal/pinfo/*.ini "$prefix/share/nieves-terminal/pinfo/"
install -m 644 share/nieves-terminal/todo/languages.ini "$prefix/share/nieves-terminal/todo/"
install -m 644 include/imgs/nt.png "$destination/include/imgs/nt.png"
install -m 644 include/imgs/nt.png "$prefix/share/pixmaps/nieves-terminal.png"
install -m 644 include/imgs/nt.png "$prefix/share/icons/hicolor/512x512/apps/nieves-terminal.png"
install -m 644 dev.nieves.terminal.desktop "$prefix/share/applications/dev.nieves.terminal.desktop"
sed -i "s|^Exec=.*|Exec=$launcher|" "$prefix/share/applications/dev.nieves.terminal.desktop"
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$prefix/share/applications" >/dev/null 2>&1 || true
fi
if [[ ! -L $launcher ]]; then ln -s "$launcher_target" "$launcher"; fi
make install-fm PREFIX="$prefix"

printf '\nNieves instalado en %s\n' "$destination"
printf '%s\n' 'El tema existente y los perfiles se conservaron. Reinicia Nieves para cargar la nueva versión.'