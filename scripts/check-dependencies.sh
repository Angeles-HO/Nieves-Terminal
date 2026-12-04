#!/usr/bin/env bash

set -u
export LC_ALL=C

root=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd) || exit 1
cd "$root" || exit 1

declare -A packages=() missing_headers=() reported_modules=()
declare -a missing=() uncertain=() modules=() flags=() compiler=()
pkg_config=${PKG_CONFIG:-pkg-config}
read -r -a compiler <<< "${CC:-cc}"

suggest_package() {
    packages["$1"]=1
}

package_for_module() {
    case $1 in
        gtk4) printf '%s' libgtk-4-dev ;;
        vte-2.91-gtk4) printf '%s' libvte-2.91-gtk4-dev ;;
        libpcre2-8) printf '%s' libpcre2-dev ;;
        gdk-pixbuf-2.0) printf '%s' libgdk-pixbuf-2.0-dev ;;
        libsoup-3.0) printf '%s' libsoup-3.0-dev ;;
        json-glib-1.0) printf '%s' libjson-glib-dev ;;
        gtksourceview-5) printf '%s' libgtksourceview-5-dev ;;
        glib-2.0|gobject-2.0|gio-2.0|gio-unix-2.0) printf '%s' libglib2.0-dev ;;
        x11) printf '%s' libx11-dev ;;
        *) return 1 ;;
    esac
}

package_for_header() {
    case $1 in
        gtk/*|gdk/*|gsk/*) printf '%s' libgtk-4-dev ;;
        vte/*) printf '%s' libvte-2.91-gtk4-dev ;;
        pcre2.h) printf '%s' libpcre2-dev ;;
        gdk-pixbuf/*) printf '%s' libgdk-pixbuf-2.0-dev ;;
        libsoup/*) printf '%s' libsoup-3.0-dev ;;
        json-glib/*) printf '%s' libjson-glib-dev ;;
        gtksourceview/*) printf '%s' libgtksourceview-5-dev ;;
        glib.h|glib/*|glib-unix.h|gio/*|gobject/*) printf '%s' libglib2.0-dev ;;
        X11/*) printf '%s' libx11-dev ;;
        *) return 1 ;;
    esac
}

printf '%s\n' 'Comprobando herramientas y dependencias del proyecto...'
if ! command -v make >/dev/null 2>&1; then
    missing+=('make no está disponible')
    suggest_package build-essential
fi
if ((${#compiler[@]} == 0)) || ! command -v "${compiler[0]}" >/dev/null 2>&1; then
    missing+=("compilador C no disponible: ${CC:-cc}")
    case ${compiler[0]:-cc} in
        cc|gcc) suggest_package build-essential ;;
        clang) suggest_package clang ;;
        *) uncertain+=('revisar el compilador personalizado indicado en CC') ;;
    esac
    compiler=()
fi
if ! command -v "$pkg_config" >/dev/null 2>&1; then
    missing+=("pkg-config no está disponible: $pkg_config")
    suggest_package pkg-config
fi
if ! command -v glib-compile-resources >/dev/null 2>&1; then
    missing+=('glib-compile-resources no está disponible')
    suggest_package libglib2.0-dev-bin
fi
if ! /usr/bin/python3 -c 'import curses, gi; gi.require_version("GdkPixbuf", "2.0"); from gi.repository import Gio, GdkPixbuf' 2>/dev/null; then
    missing+=('Nex necesita Python 3 con curses, PyGObject y GdkPixbuf')
    suggest_package python3-gi
    suggest_package gir1.2-gdkpixbuf-2.0
fi
if ! /usr/bin/python3 -c 'import gi; gi.require_version("Gst", "1.0"); gi.require_version("GstApp", "1.0"); gi.require_version("GstPbutils", "1.0"); from gi.repository import Gst, GstApp, GstPbutils' 2>/dev/null; then
    missing+=('iav necesita PyGObject y los bindings de GStreamer')
    suggest_package python3-gi
    suggest_package gir1.2-gstreamer-1.0
    suggest_package gir1.2-gst-plugins-base-1.0
elif ! /usr/bin/python3 -c 'import gi; gi.require_version("Gst", "1.0"); from gi.repository import Gst; Gst.init(None); assert all(Gst.ElementFactory.find(name) for name in ("playbin3", "appsink", "videoconvert", "videoscale", "videorate", "autoaudiosink", "matroskademux", "vp8dec"))' 2>/dev/null; then
    missing+=('iav necesita los plugins base y good de GStreamer')
    suggest_package gstreamer1.0-plugins-base
    suggest_package gstreamer1.0-plugins-good
fi
if ! /usr/bin/python3 -c 'import cairo; import gi; gi.require_version("Gdk", "4.0"); from gi.repository import Gdk' 2>/dev/null; then
    missing+=('iav necesita pycairo y los bindings de GDK 4')
    suggest_package python3-cairo
    suggest_package gir1.2-gtk-4.0
fi
if ! /usr/bin/python3 -c 'import gi; gi.require_version("Gst", "1.0"); from gi.repository import Gst; Gst.init(None); assert Gst.ElementFactory.find("avdec_h264")' 2>/dev/null; then
    printf '%s\n' 'Opcional para H.264 y otros codecs: gstreamer1.0-libav'
fi
if find tests -type f -name '*.py' -print -quit 2>/dev/null | grep -q . &&
    ! command -v python3 >/dev/null 2>&1; then
    missing+=('python3 no está disponible para las pruebas')
    suggest_package python3
fi

if command -v make >/dev/null 2>&1; then
    if declared=$(make -s --no-print-directory -f Makefile \
        --eval="nieves-dependency-modules: ; @printf '%s\n' \"\$(GUI_PACKAGES) \$(SHELL_PACKAGES)\"" \
        nieves-dependency-modules); then
        read -r -a modules <<< "$declared"
    else
        uncertain+=('no se pudieron leer las dependencias del Makefile')
    fi
else
    uncertain+=('no se pudieron leer las dependencias del Makefile sin make')
fi

if command -v "$pkg_config" >/dev/null 2>&1; then
    if "$pkg_config" --exists gtk4-x11; then modules+=(x11); fi
    for module in "${modules[@]}"; do
        [[ -n ${reported_modules[$module]+yes} ]] && continue
        reported_modules["$module"]=1
        if "$pkg_config" --exists "$module"; then
            module_flags=$("$pkg_config" --cflags "$module") || {
                uncertain+=("no se pudieron obtener las opciones de $module")
                continue
            }
            read -r -a module_flags_array <<< "$module_flags"
            flags+=("${module_flags_array[@]}")
            if ((${#compiler[@]})); then
                if module_libs=$("$pkg_config" --libs "$module"); then
                    read -r -a module_libs_array <<< "$module_libs"
                    if ! link_error=$(printf 'int main(void) { return 0; }\n' |
                        "${compiler[@]}" -x c - "${module_libs_array[@]}" -o /dev/null 2>&1); then
                        missing+=("no se pudo enlazar el módulo $module")
                        if package=$(package_for_module "$module"); then suggest_package "$package"; fi
                        uncertain+=("revisar el enlace de $module: $link_error")
                    fi
                else
                    uncertain+=("no se pudieron obtener las bibliotecas de $module")
                fi
            fi
        else
            missing+=("módulo pkg-config ausente: $module")
            if package=$(package_for_module "$module"); then
                suggest_package "$package"
            else
                uncertain+=("identificar el paquete de desarrollo para $module")
            fi
        fi
    done
else
    uncertain+=('no se pudieron comprobar los módulos pkg-config ni sus opciones')
fi

if ((${#compiler[@]})); then
    checked=0
    while IFS= read -r -d '' file; do
        ((checked+=1))
        if ! diagnostics=$("${compiler[@]}" -std=c11 -I"$root/include" "${flags[@]}" \
            -x c -E "$file" -o /dev/null 2>&1); then
            header=
            if [[ $diagnostics =~ fatal\ error:\ ([^:]+):\ No\ such\ file\ or\ directory ]]; then
                header=${BASH_REMATCH[1]}
            elif [[ $diagnostics =~ fatal\ error:\ \'([^\']+)\'\ file\ not\ found ]]; then
                header=${BASH_REMATCH[1]}
            fi
            if [[ -n $header ]]; then
                if [[ -z ${missing_headers[$header]+yes} ]]; then
                    missing_headers["$header"]=$file
                    missing+=("cabecera ausente: $header (detectada en $file)")
                    if package=$(package_for_header "$header"); then
                        suggest_package "$package"
                    else
                        uncertain+=("identificar el origen de la cabecera $header")
                    fi
                fi
            else
                uncertain+=("no se pudo analizar $file: $diagnostics")
            fi
        fi
    done < <(find . \( -type d \( -name .git -o -name build -o -name .venv -o -name node_modules \) -prune \) \
        -o \( -type f \( -name '*.c' -o -name '*.h' \) -print0 \))
    printf 'Archivos C y cabeceras analizados: %d\n' "$checked"
    if ! printf '#include <math.h>\nint main(void) { return (int)sin(0.5); }\n' |
        "${compiler[@]}" -x c - -lm -o /dev/null >/dev/null 2>&1; then
        uncertain+=('no se pudo enlazar una prueba de C con libm; revisar compilador, libc y biblioteca matemática')
    fi
else
    uncertain+=('no se pudieron analizar las cabeceras sin compilador')
fi

printf '\n%s\n' 'Resumen:'
if ((${#missing[@]})); then
    printf '  Falta: %s\n' "${missing[@]}"
else
    if ((${#uncertain[@]})); then
        printf '%s\n' '  Sin faltantes confirmados; hay comprobaciones pendientes.'
    else
        printf '%s\n' '  No se detectaron dependencias faltantes.'
    fi
fi
if ((${#packages[@]})); then
    mapfile -t sorted_packages < <(printf '%s\n' "${!packages[@]}" | sort)
    printf '  Paquetes sugeridos para Debian/Ubuntu/Mint: %s\n' "${sorted_packages[*]}"
    printf '  Instalación manual: sudo apt install %s\n' "${sorted_packages[*]}"
fi
if ((${#uncertain[@]})); then
    printf '  Revisar: %s\n' "${uncertain[@]}"
fi
if ((${#missing[@]} || ${#uncertain[@]})); then exit 1; fi