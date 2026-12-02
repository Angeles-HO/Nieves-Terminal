# Nex - Nievex Explorer

# Especificación: `nex`, explorador de archivos de Nieves

## 1. Objetivo y alcance

Explorador de archivos en la terminal, con navegación por teclado y mouse,
íconos por tipo, vista previa, apertura en editores y metadatos opcionales.

**Versión 1 (este documento):** navegar, previsualizar, abrir y ver metadatos.
**Fuera de la versión 1:** copiar, mover, renombrar, eliminar, selección
múltiple y búsqueda recursiva (ver §14, fase 2). La versión 1 no modifica ningún archivo.

Funciona dentro de la ventana de Nieves (con integraciones) y en cualquier otra
terminal (con las alternativas de §11).

## 2. Uso

    nex [DIR]               abre el explorador en DIR (por defecto, la cwd)
    nex -h | --help         ayuda
    nex --hidden            empieza mostrando los archivos ocultos
    nex --no-preview        empieza sin el panel de vista previa
    nex --pick              modo selector: al elegir un archivo con Enter, imprime su
                           ruta en stdout y sale (para usar en scripts: vim "$(nex --pick)")

Códigos de salida: 0 normal · 1 no se pudo abrir DIR · 2 uso incorrecto ·
130 cancelado en modo `--pick`.
Respeta el catálogo de opciones reservadas; registrar sus opciones en él.

## 3. Disposición

    ╭──────────────────────────────────────────────────────────────────────────────────────────╮
    │ ▣ ~/Escritorio/Proyectos/nieves-terminal/src            12/48 · nombre ▲ · ocultos: no   │
    ╰──────────────────────────────────────────────────────────────────────────────────────────╯
    ╭ Accesos ──────────╮╭ src ──────────────────────────╮╭ main.c · 4.2 KB ─────────────────╮
    │ ⌂ Home            ││ ▸ ..                          ││   1 #include <gtk/gtk.h>         │
    │ ▸ Escritorio      ││ ▸ gui                         ││   2 #include "app.h"             │
    │ ▸ Descargas       ││ ▸ shell                       ││   3                              │
    │ ▸ Documentos      ││ ▸ themes                      ││   4 int main(int argc, char **a… │
    │ ▸ Imágenes        ││ ◇ app.c                       ││   5 {                            │
    │ ▸ Música          ││ ◇ app.h                       ││   6     GtkApplication *app;     │
    │ ▸ Vídeos          ││▶◇ main.c                      ││   …                              │
    │ ─ Fijados ─       ││ ⚙ meson.build                 ││                                  │
    │ ▸ nieves-terminal ││ ≡ README.md                   ││                                  │
    │ ▸ sigad-pagos     ││ ✱ build.sh                    ││                                  │
    │ ─ Discos ─        ││ ↪ latest → ../build           ││                                  │
    │ ◫ Backup 1TB      ││                               ││                                  │
    ╰───────────────────╯╰───────────────────────────────╯╰──────────────────────────────────╯
     ↑↓ mover · Enter abrir · ← subir · p vista previa · i metadatos · . ocultos · o gestor · q salir

### 3.1 Barra superior

- Ícono de carpeta + ruta actual. `$HOME` se abrevia como `~`. Si no entra, se recorta
  por el medio: `~/…/nieves-terminal/src`.
- A la derecha: posición `seleccionado/total`, orden actual con su sentido, y si los
  ocultos están visibles.
- Clic en un segmento de la ruta = ir a esa carpeta.

### 3.2 Panel izquierdo: accesos (estático)

- **Accesos**: Home y las carpetas de usuario XDG con su nombre localizado
  (`g_get_user_special_dir`: Escritorio, Descargas, Documentos, Imágenes, Música,
  Vídeos). Solo las que existen.
- **Fijados**: los marcadores de GTK (`~/.config/gtk-3.0/bookmarks`), que son los
  mismos que muestra Nemo en su barra lateral. Solo lectura en la versión 1.
- **Discos**: montajes de `/proc/self/mounts` bajo `/media`, `/run/media` y `/mnt`,
  con su etiqueta (o el nombre de la carpeta).
- La entrada que corresponde a la carpeta actual (o a una de sus carpetas superiores)
  queda resaltada.

### 3.3 Panel central: lista (principal)

- Una entrada por línea, en vertical: `<ícono> <nombre>`.
- `..` primero (salvo en `/`), después carpetas, después archivos.
- Orden natural (`file2` antes que `file10`), sin distinguir mayúsculas.
- Nombres largos recortados con `…`. Symlinks: `nombre → destino` (destino atenuado).
  Symlink roto: en `ls_broken_symlink_color`.
- Con metadatos activados (§8), columnas adicionales alineadas a la derecha.

### 3.4 Panel derecho: vista previa

- Se muestra u oculta con `p`. Su contenido depende del tipo (§7).
- Título: nombre del archivo y tamaño.

### 3.5 Pie

- Atajos del contexto actual (cambian según el panel con foco), y mensajes temporales
  (`Ruta copiada`, `Permiso denegado`) durante ~3 s.

### 3.6 Tamaños (clases compartidas de los módulos)

- **Grande** (≥ 120 columnas): los tres paneles. Accesos 20 · lista 40 % · vista previa el resto.
- **Mediano** (60–119): accesos + lista. La vista previa, al abrirla, reemplaza la
  lista en pantalla completa; `Esc` vuelve.
- **Chico** (< 60 columnas o < 15 filas): solo la lista; los accesos con `Tab`
  como superposición.
- Al redimensionar (SIGWINCH), se reacomoda sin perder la selección ni el scroll.

## 4. Íconos por tipo

### 4.1 Conjuntos

- `fm_icons = auto | nerd | unicode | none` en el tema/perfil.
  - `nerd`: glifos de Nerd Fonts (requiere una fuente parcheada).
  - `unicode`: símbolos de ancho 1 que tiene cualquier fuente monoespaciada (por defecto).
  - `none`: sin íconos (solo el color).
  - `auto`: `nerd` si la fuente configurada contiene un glifo de prueba de Nerd Fonts
    (comprobación con Pango), si no `unicode`.
- Nunca emojis: tienen otro ancho y no siguen el tema.
- Todo ícono ocupa exactamente una columna (verificar con `wcwidth`).

### 4.2 Categorías (conjunto unicode por defecto)

| Categoría                                                                           | Ícono | Color                     |
| ----------------------------------------------------------------------------------- | ----- | ------------------------- |
| Carpeta                                                                             | `▸`   | `ls_directory_color`      |
| Carpeta superior `..`                                                               | `▸`   | atenuado                  |
| Código fuente                                                                       | `◇`   | `normal_text_color`       |
| Configuración (`.conf`, `.ini`, `.toml`, `.yml`, `.json`, `Makefile`, `Dockerfile`) | `⚙`   | `normal_text_color`       |
| Documento / texto (`.md`, `.txt`, `.rst`)                                           | `≡`   | `normal_text_color`       |
| PDF                                                                                 | `▥`   | `normal_text_color`       |
| Imagen                                                                              | `◩`   | `normal_text_color`       |
| Vídeo                                                                               | `▶`   | `normal_text_color`       |
| Audio                                                                               | `♪`   | `normal_text_color`       |
| Comprimido                                                                          | `▤`   | `ls_archive_color`        |
| Ejecutable                                                                          | `✱`   | `ls_executable_color`     |
| Enlace simbólico                                                                    | `↪`   | `ls_symlink_color`        |
| Enlace roto                                                                         | `↪`   | `ls_broken_symlink_color` |
| Binario / desconocido                                                               | `·`   | atenuado                  |
| Archivos de respaldo (`.old`, `~`)                                                  | `≡`   | `ls_old_color`            |

- Los archivos ocultos usan el color de su categoría atenuado.
- Los colores salen de las claves `ls_*` del tema, para que coincidan con `ls`.

### 4.3 Detección del tipo (en este orden)

1. Carpeta / symlink / ejecutable (por `lstat`/`stat` y permisos).
2. Nombres especiales exactos (`Makefile`, `Dockerfile`, `LICENSE`, `.gitignore`…).
3. Extensión.
4. Para los desconocidos, `g_content_type_guess` con los primeros 4 KB.

### 4.4 Reglas configurables

- El mapa de nombres/extensiones → categoría y categoría → ícono (por conjunto)
  vive en un INI: el incluido en `share/nieves-terminal/fm/icons.ini` y el del
  usuario en `$XDG_CONFIG_HOME/nieves-terminal/fm/icons.ini`, que lo sobrescribe
  por clave. Mismo esquema que las reglas de `pinfo`.

## 5. Navegación

### 5.1 Teclado

| Tecla                                            | Acción                                                                                  |
| ------------------------------------------------ | --------------------------------------------------------------------------------------- |
| `↑` `↓` / `k` `j`                                | Mover la selección                                                                      |
| `RePág` `AvPág`                                  | Una página                                                                              |
| `Inicio` `Fin` / `g` `G`                         | Primero / último                                                                        |
| `Enter` / `→` / `l`                              | Carpeta: entrar. Archivo: abrir vista previa (o, en `--pick`, elegirlo)                 |
| `←` / `h` / `Retroceso`                          | Subir a la carpeta superior, dejando seleccionada la carpeta de la que se salió         |
| `Tab` / `Shift+Tab`                              | Cambiar el foco: accesos → lista → vista previa                                         |
| `/`                                              | Filtrar la carpeta actual mientras se escribe (sin distinguir mayúsculas; `Esc` limpia) |
| `.`                                              | Mostrar / ocultar archivos ocultos                                                      |
| `i`                                              | Mostrar / ocultar metadatos (§8)                                                        |
| `p`                                              | Mostrar / ocultar la vista previa                                                       |
| `s`                                              | Cambiar el orden: nombre → tamaño → fecha (repetir invierte el sentido)                 |
| `o`                                              | Abrir en el gestor de archivos gráfico (§6.1)                                           |
| `e`                                              | Abrir con el editor externo o IDE (§6.3)                                                |
| `E`                                              | Abrir con el editor externo o IDE (§6.3)                                                |
| `x`                                              | Abrir con la aplicación predeterminada del sistema                                      |
| `t`                                              | Abrir la carpeta actual en una pestaña nueva de Nieves                                  |
| `y`                                              | Copiar la ruta completa del elemento seleccionado                                       |
| `r`                                              | Recargar                                                                                |
| `q`                                              | Salir y **cambiar la shell a la carpeta actual**                                        |
| `Q` / `Esc` (sin filtro ni vista previa abierta) | Salir sin cambiar de carpeta                                                            |
| `?`                                              | Ayuda de teclas en una superposición                                                    |

- Ningún atajo usa `Ctrl+Shift`, que está reservado para la ventana de Nieves.
- Se puede elegir qué hace `q` (`fm_quit_cd = true|false`, por defecto `true`).
  Dentro de una tubería, o con `nex` ejecutado fuera de `nieves-shell`, no puede
  cambiar el directorio de la shell: avisarlo en la ayuda.

### 5.2 Mouse

- Clic: seleccionar. Doble clic: igual que `Enter`. Rueda: desplazar el panel bajo el
  puntero. Clic en los accesos: ir. Clic en la ruta: ir a ese segmento.
- Recordatorio en la ayuda: `Shift+arrastrar` para seleccionar texto en VTE.

Diagnóstico con Nex real en VTE: antes del cambio, Ctrl+clic sobre un nombre
recortado hizo que la ventana reconociera solo el fragmento visible y mostrara su
diálogo; con `nombre con espacios.txt` reconoció `espacios.txt` y también mostró
el diálogo. Nex ahora reserva esos clics mientras está en primer plano y resuelve
la entrada completa. Al salir, los enlaces normales de la ventana vuelven a funcionar.
La reserva es específica de Nex: la ventana todavía no detecta automáticamente los
modos de mouse de otras aplicaciones, porque esta versión de VTE no los expone.

### 5.3 Historial

- `Alt+←` / `Alt+→`: atrás / adelante entre carpetas visitadas en la sesión.
- Al volver a una carpeta, restaurar la selección y el scroll que tenía.
- Las carpetas visitadas se registran en `z` igual que un `cd`.

## 6. Abrir

### 6.1 Gestor de archivos gráfico (`o`)

- Hay entorno gráfico si `WAYLAND_DISPLAY` o `DISPLAY` están definidos.
- Carpeta seleccionada o carpeta actual: `gio open` (o `xdg-open`).
- Archivo: abrir su carpeta **con el archivo seleccionado**, usando D-Bus
  `org.freedesktop.FileManager1.ShowItems` (lo soportan Nemo, Nautilus y Dolphin);
  si no responde, abrir solo la carpeta.
- Sin entorno gráfico: mensaje `no hay entorno gráfico` y no hace nada.
- Proceso desacoplado: `nex` sigue abierto.

### 6.2 Vista previa (`Enter` sobre un archivo / `p`)

Ver §7.

### 6.3 Editores

- **`e` / `E` — editor externo o IDE**: `editor_command` de `nieves.conf`, con marcadores
  `{file}` y `{line}` (por ejemplo `code -g {file}:{line}`), en un proceso desacoplado.
  Sin `editor_command`: `$VISUAL`, después `$EDITOR`, en la misma terminal
  (suspender `nex`, restaurar la terminal, ejecutar el editor y volver a `nex` al cerrarlo).
  Sin ninguno: vista previa de solo lectura y mensaje; `a` permite elegir una aplicación registrada.
- **`x` — aplicación predeterminada**: `gio open <archivo>`.
- **Seguridad**: nunca ejecutar el archivo seleccionado. Un ejecutable con `x` se
  abre con su aplicación asociada; si no la tiene, mensaje y nada más.

## 7. Vista previa por tipo

| Tipo                                 | Vista previa                                                                                    |
| ------------------------------------ | ----------------------------------------------------------------------------------------------- |
| Carpeta                              | Su contenido (las primeras entradas, con íconos) y la cantidad                                  |
| Texto / código / configuración       | Contenido con números de línea; tabs como 4 espacios; los primeros 256 KB y un aviso si hay más |
| JSON                                 | Formateado con los colores de `req` (si no es válido, como texto)                               |
| Imagen                               | Con `icat` en la ventana de Nieves; en otra terminal, la representación en bloques              |
| PDF                                  | Primera página con `preview` (requiere `pdftoppm`); si no está, metadatos                       |
| Vídeo / audio / comprimido / binario | Metadatos ampliados (§8.2), sin contenido                                                       |
| Symlink                              | La vista previa de su destino, con `→ destino` en el título                                     |
| Sin permiso de lectura               | `Permiso denegado`                                                                              |

- Con el foco en la vista previa: `↑↓`, `RePág`/`AvPág`, `Inicio`/`Fin` desplazan
  el contenido; `Esc` devuelve el foco a la lista.
- Al mover la selección rápido, cargar la vista previa con un debounce de ~150 ms, y
  cancelar una carga en curso si la selección cambia.
- Detección de binario: bytes NUL o más de un 30 % de bytes no imprimibles en los primeros 8 KB.
- La lectura nunca sigue cargando un archivo que crece (lee hasta el límite y se detiene).

## 8. Metadatos (`i`)

### 8.1 Columnas en la lista

- Ocultas por defecto (`fm_metadata = false`). Con `i`: tamaño, fecha de
  modificación y permisos; con ancho suficiente, también el dueño.
  ◇ main.c 4.2 KB hace 2 h rw-r--r-- ezperez
- Tamaño: legible (`4.2 KB`, `1.3 GB`); en carpetas, la cantidad de elementos
  (calculada sin bloquear; `…` mientras se calcula).
- Fecha: relativa (`hace 2 h`, `ayer`, `12 nov`); `fm_date = relative|absolute`.
- Las columnas se ocultan de derecha a izquierda si no entran (dueño → permisos → fecha).

### 8.2 Detalle del elemento seleccionado

- En la cabecera de la vista previa (o en el pie en tamaño mediano/chico):
  nombre completo, ruta, tamaño exacto en bytes, tipo MIME, permisos en
  `rwx` y octal, dueño:grupo, fechas de modificación, acceso y cambio, destino del
  symlink e inodo.

## 9. Ocultos (`.`)

- Ocultos = empiezan con `.`. Por defecto no se muestran (`fm_show_hidden = false`,
  o `--hidden`). La barra superior indica el estado.
- Al ocultarlos, si el seleccionado era oculto, seleccionar el más cercano visible.

## 10. Rendimiento y casos límite

- Lectura de la carpeta asíncrona: mostrar las entradas a medida que llegan, con un
  indicador `cargando…`. Carpetas de 100 000 entradas sin bloquear.
- Dibujo virtualizado: solo las filas visibles.
- Actualización automática con `GFileMonitor`: archivos creados, borrados o
  renombrados aparecen sin `r`, conservando la selección.
- Carpeta actual eliminada mientras se mira: subir a la superior existente más cercana, con aviso.
- Nombres con bytes que no son UTF-8 o con caracteres de control: mostrar con escapes
  (`\x9f`), nunca imprimirlos tal cual.
- Carpeta sin permiso de lectura: no entrar, mensaje `Permiso denegado`.
- Sistemas de archivos de red o FUSE lentos: la lectura asíncrona y los timeouts de la
  vista previa evitan que la interfaz se congele.
- Pantalla alternativa, ocultar el cursor y restaurar siempre la terminal (atexit +
  señales), igual que `mon`.

## 11. Dentro y fuera de Nieves

| Función                        | En la ventana de Nieves | En otra terminal                     |
| ------------------------------ | ----------------------- | ------------------------------------ |
| Vista previa de imágenes y PDF | `icat` / `preview`      | Representación en bloques            |
| `e` editor externo             | Editor externo          | Editor externo                       |
| `t` pestaña nueva              | Por el socket           | No disponible (mensaje)              |
| `y` copiar ruta                | Portapapeles nativo     | `wl-copy` / `xclip` / `xsel`         |
| `q` con cambio de carpeta      | Sí (comando interno)    | Solo si se ejecuta en `nieves-shell` |

## 12. Configuración

En el tema/perfil: `fm_icons`, `fm_*` de colores solo si se quiere separar de `ls_*`
(si no, se usan las `ls_*`).
En `nieves.conf`: `fm_show_hidden`, `fm_metadata`, `fm_preview`, `fm_date`,
`fm_quit_cd`, `fm_sort = name|size|date`, `editor_command`.

## 13. Pruebas

- Íconos: cada categoría por extensión, por nombre especial y por contenido; los tres
  conjuntos; todo ícono de ancho 1; colores tomados de `ls_*`.
- Navegación: entrar/subir conservando la selección; historial atrás/adelante; filtro;
  orden natural; ocultos.
- Vista previa: texto > 256 KB, binario, JSON válido e inválido, symlink roto,
  sin permisos, imagen y PDF con y sin `pdftoppm`; debounce y cancelación.
- Abrir: `ShowItems` con un servicio D-Bus de prueba; `editor_command` con `{file}`
  y `{line}`; `$EDITOR` suspendiendo y restaurando la terminal; sin entorno gráfico.
- `q` cambia la cwd de la shell; `Q` no; `--pick` imprime la ruta y devuelve 0, y
  devuelve 130 si se cancela.
- Rendimiento: carpeta de 100 000 entradas (abrir sin bloquear, desplazarse fluido).
- Robustez: nombres no UTF-8, carpeta borrada mientras se mira, restauración de la
  terminal al matar el proceso.
- Tamaños: capturas de los tres tamaños con Xvfb.

## 14. Fase 2 (no ahora)

- Operaciones: copiar, cortar, pegar, renombrar, carpeta/archivo nuevo, enviar a la
  papelera (`gio trash`, nunca borrado directo), con confirmación y deshacer de la
  última operación.
- Selección múltiple y un panel de portapapeles (como el de la captura).
- Búsqueda recursiva por nombre.
- Estado de Git por archivo (modificado, nuevo, ignorado), reutilizando las consultas
  del prompt con su límite de tiempo.
- Editar los fijados (agregar/quitar marcadores).
