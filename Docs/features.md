# Funcionalidades, uso y configuración

Los comandos que comienzan con `./build/` se ejecutan desde la raíz del proyecto. Para instalar y compilar Nieves, consulta el [README](../README.md#instalación).

## Configuración visual

En `theme.conf`, `normal_text_color`, `normal_text_font_family`, `normal_text_font_weight` y `normal_text_font_size` configuran todo el texto del terminal; VTE usa una sola fuente y tamaño para todas las secciones. Los colores del prompt se configuran con `user_section_color`, `host_section_color`, `arroba_section_color`, `directory_section_color` (también `dir_section_color`) y `symbol_section_color`. Los pesos se configuran independientemente con `user_section_font_weight`, `host_section_font_weight`, `directory_section_font_weight` y `symbol_section_font_weight` (`bold` o `normal`). Los colores aceptan nombres o valores hexadecimales. También puedes configurar `terminal_background`, `window_width` y `window_height`.

### Prioridad del tema

Al iniciar Nieves se usa la primera opción disponible, en este orden:

1. El perfil indicado con `--profile nombre` (también `--p` o `-p`).
2. El perfil indicado en la variable de entorno `NIEVES_PROFILE`, si no está vacía.
3. La selección recordada tras usar `profile -p nombre`.
4. El archivo `theme.conf` del directorio desde el que se inicia Nieves.
5. El `theme.conf` incluido en el proyecto.
6. Los valores predeterminados incorporados, si no se puede abrir ninguno de los anteriores.

En los tres primeros casos, el nombre puede ser `default` (el tema del proyecto), `config` (el tema de usuario) o un perfil guardado. `config` corresponde a `$XDG_CONFIG_HOME/nieves-terminal/theme.conf`, o a `~/.config/nieves-terminal/theme.conf` si `XDG_CONFIG_HOME` no es una ruta absoluta. Puedes copiar el archivo del proyecto a esa ubicación y editarlo; Nieves no lo crea ni sobrescribe.

Si el perfil indicado por argumento o variable no existe o es inválido, Nieves informa del error y no inicia. Si la selección recordada no está disponible, avisa y continúa con el tema local. Solo se carga un archivo: sus opciones ausentes usan los valores predeterminados incorporados, sin combinarse con otros archivos. Los valores inválidos se informan en la salida de errores.

### Perfiles visuales

Puedes guardar una copia de los ajustes visuales actuales, listar los perfiles y abrir la ventana con uno de ellos:

```sh
./build/nieves-terminal --save-profile trabajo
./build/nieves-terminal --list-profiles
./build/nieves-terminal --profile trabajo
./build/nieves-terminal --delete-profile trabajo
```

También puedes usar los alias `--sp`, `--lp`, `--p` (o `-p`) y `--dp`, respectivamente:

```sh
./build/nieves-terminal --dp trabajo
./build/nieves-terminal --sp trabajo
./build/nieves-terminal --lp
./build/nieves-terminal --p trabajo
```

Dentro de Nieves, usa:

```sh
profile -l
profile -p main
profile -p default
profile -p config
```

`profile -l` muestra `default`, `config` y los perfiles guardados. `default` usa el tema incluido en el proyecto; `config` usa el tema de usuario y requiere que exista. `profile -p nombre` aplica el perfil a la ventana y la shell actuales, y lo recuerda para las próximas ventanas. No modifica otras ventanas ya abiertas. Si se elimina el perfil seleccionado, Nieves avisa y vuelve a la prioridad sin selección. Si se cambia de perfil mientras Preferencias está abierta, cierra y vuelve a abrir esa ventana antes de guardar.

Los mismos argumentos de inicio funcionan con `./build/nieves-shell`. Los perfiles se guardan en `~/.config/nieves-terminal/profiles/` o en `$XDG_CONFIG_HOME/nieves-terminal/profiles/` cuando `XDG_CONFIG_HOME` es absoluto. El nombre admite letras ASCII, números, guiones y guiones bajos; `default` y `config` están reservados. Guardar no sobrescribe un perfil existente. Eliminar borra el archivo sin confirmación y no cambia ventanas ya abiertas. Cada perfil es un archivo `.conf` editable con los mismos ajustes que `theme.conf`. Un argumento `--profile` o la variable `NIEVES_PROFILE` reemplaza la selección recordada solo para esa instancia. Si se selecciona un perfil inexistente explícitamente, Nieves muestra un error.

Desde el menú del botón derecho, **Preferencias** permite editar el perfil seleccionado con una vista previa independiente. Si la ventana se abrió sin perfil, indica un nombre nuevo para crearlo. **Aplicar** guarda los ajustes y cambia la fuente y los colores de la terminal actual; **Restaurar** recupera los últimos valores aplicados y **Cancelar** descarta los cambios pendientes. El perfil se reescribe con las opciones admitidas, sin conservar comentarios. Los colores del prompt, sugerencias, módulos y `ls` se cargan al iniciar la shell, por lo que requieren abrir otra instancia con el perfil guardado; el tamaño configurado es el tamaño inicial de la ventana. No cambia la selección predeterminada de otras ventanas.

La pestaña **Terminal** permite ajustar **Opacidad (%)**, también disponible como `window_opacity` en `theme.conf` y los perfiles. Acepta enteros de 0 a 100; 100 es opaco y es el valor predeterminado para perfiles antiguos. El ajuste afecta a toda la ventana, incluido el texto, y solicita transparencia para la barra superior cuando el gestor de ventanas lo permite. En X11 requiere un compositor; otros entornos pueden no aplicar la transparencia a sus decoraciones. La vista previa se actualiza sin modificar la ventana hasta pulsar **Aplicar**.

### Colores de `ls`

Para GNU `ls`, `theme.conf` permite configurar `ls_color` (archivos normales), `ls_directory_color`, `ls_symlink_color`, `ls_broken_symlink_color`, `ls_executable_color`, `ls_archive_color` (archivos comprimidos y tar) y `ls_old_color` (archivos `.old`). `ls_file_color` también se acepta como alias de `ls_color`. Los valores vacíos conservan las reglas de `LS_COLORS` existentes; `ls_font_weight` aplica `normal` o `bold` a las reglas configuradas. Los colores se aplican al iniciar Nieves y solo se muestran cuando `ls` tiene habilitado el color, por ejemplo con `ls --color=auto` o un alias equivalente.

## Uso de la terminal

El prompt muestra `usuario@equipo:directorio$` (o `#` como root), y abrevia el directorio personal como `~`. `user_section_color`, `host_section_color`, `arroba_section_color`, `directory_section_color` y `symbol_section_color` configuran cada parte por separado; `prompt_color` queda como color predeterminado para las partes no especificadas. `cd` cambia el directorio actual; sin argumentos, vuelve a `HOME`. `help` muestra los comandos internos disponibles y `exit` cierra la terminal. Los demás comandos se pasan a `/bin/sh`.

Dentro de un repositorio Git, el prompt muestra la rama actual entre el directorio y el símbolo, por ejemplo `usuario@equipo:~/proyecto (main) $`. También funciona en subdirectorios, worktrees y submódulos. Con HEAD separado, incluso durante un rebase, muestra los primeros siete caracteres del commit. Si Git no está disponible o no hay repositorio, no se muestra ninguna rama.

`git_branch_color` (también `git_section_color`) configura el color de la rama y acepta nombres o `#RRGGBB`; si se omite, usa `prompt_color`. `git_branch_font_weight` acepta `normal` o `bold` y por defecto es `normal`. Con `git_show_dirty=true`, una estrella indica cambios preparados, sin preparar o archivos no rastreados; por defecto está desactivado porque consultar el estado puede ser lento en repositorios grandes. No se admite `git_branch_height`: VTE utiliza el mismo tamaño de fuente para todo el texto, configurado mediante `normal_text_font_size`.

Después de cada comando, el prompt muestra su código de salida y duración, por ejemplo `[✗ 1 · 12.4s]`. Una línea vacía conserva el resultado anterior; los procesos terminados por una señal usan el código habitual de 128 más el número de señal.

En modo interactivo, el historial conserva los últimos 100 comandos en `~/.nieves_history`. Desde dos caracteres, sugiere el comando coincidente más reciente; el color y peso se configuran con `autocomplete_color` y `autocomplete_font_weight`. `Tab` completa comandos internos, ejecutables del `PATH` o rutas, escapando espacios y caracteres especiales según las comillas. No se completan nombres con caracteres de control ni se interpretan expansiones de la shell durante la búsqueda.

### Atajos

| Tecla                     | Acción                                                                                             |
| ------------------------- | -------------------------------------------------------------------------------------------------- |
| `↑` / `↓`                 | Recorrer el historial de comandos.                                                                 |
| `←` / `→`                 | Mover el cursor; `→` al final acepta la sugerencia del historial.                                  |
| `Home` / `Ctrl+A`         | Ir al inicio de la línea.                                                                          |
| `End` / `Ctrl+E`          | Ir al final de la línea.                                                                           |
| `Backspace` / `Delete`    | Borrar el carácter anterior / el carácter bajo el cursor.                                          |
| `Ctrl+U`                  | Borrar la línea.                                                                                   |
| `Ctrl+W`                  | Borrar la palabra anterior.                                                                        |
| `Tab`                     | Completar; dos pulsaciones consecutivas muestran candidatos cuando no hay más prefijo común.       |
| `Ctrl+C`                  | Cancelar la línea o interrumpir el comando; en la ventana gráfica copia si hay texto seleccionado. |
| `Ctrl+D`                  | Cerrar la shell si la línea está vacía; en otro caso, borrar el carácter bajo el cursor.           |
| `Ctrl+L`                  | Limpiar la pantalla y volver a mostrar la línea actual.                                            |
| `Ctrl+Shift+C`            | Copiar el texto seleccionado en la ventana gráfica.                                                |
| `Ctrl+V` / `Ctrl+Shift+V` | Pegar desde el portapapeles en la ventana gráfica.                                                 |
| `Ctrl+Shift+F`            | Abrir la búsqueda en la ventana gráfica.                                                           |
| `Enter` / `Shift+Enter`   | En la búsqueda, ir a la coincidencia siguiente / anterior.                                         |
| `Esc`                     | Cerrar la barra de búsqueda.                                                                       |

La búsqueda es literal y sensible a mayúsculas; recorre el contenido visible y el historial de la terminal y continúa desde el otro extremo al llegar al límite. El menú del botón derecho ofrece copiar, pegar, seleccionar todo, buscar y cerrar. En el prompt, el texto pegado no se ejecuta hasta pulsar `Enter`; los saltos de línea y tabulaciones interiores se convierten en espacios.

### Imágenes con `icat`

Dentro de Nieves, `icat` muestra una imagen a partir de su ruta:

```sh
icat include/imgs/animal.jpg
icat "mis imágenes/foto.png"
```

Acepta una ruta por ejecución y formatos que GdkPixbuf pueda decodificar, como PNG, JPEG y WebP. En la ventana gráfica, la imagen aparece entre el comando y el siguiente prompt, ajustada al espacio disponible y a un máximo de 320 × 240 píxeles. Las imágenes se ocultan temporalmente mientras se ejecuta cualquier comando externo y se restauran al terminar, para que no cubran aplicaciones como `htop`. `clear` elimina las imágenes visibles.

Al ejecutar `nieves-shell` en otra terminal, `icat` utiliza una representación de color compatible con terminales de texto. La salida debe ser una terminal interactiva; no se puede redirigir a un archivo o tubería.

### Alias de Nieves

```sh
alias -c "ll" "ls -la" "Listar archivos"
alias -ev "ll" "ls -lh"
alias -ed "ll" "Listado detallado"
alias -l
alias -i "ll"
alias -rm "ll"
```

`-c` crea o sobrescribe el alias; la descripción es opcional. `-ev` cambia solo el comando y `-ed` solo la descripción. Los nombres admiten hasta 64 letras ASCII, números, guiones y guiones bajos, excepto los nombres de comandos internos reservados. Los alias se expanden al escribir su nombre como primera palabra, aceptan argumentos adicionales y pueden encadenarse; se rechazan los ciclos. Los que apuntan a `cd` o `icat` admiten sus argumentos habituales, pero los operadores de shell compuestos deben ejecutarse como comandos externos. Los valores se interpretan como comandos únicamente al invocar el alias.

Se guardan en `$XDG_CONFIG_HOME/nieves-terminal/aliases.conf` cuando `XDG_CONFIG_HOME` es absoluto, o en `~/.config/nieves-terminal/aliases.conf` en otro caso. Los cambios se guardan de forma atómica y están disponibles en otras instancias. Estos alias tienen prioridad sobre los de Bash con el mismo nombre y no modifican `~/.bashrc_nt`; la gestión mediante `alias` muestra solo los de Nieves.

### Configuración de Bash

Para habilitar alias, funciones y variables de Bash en comandos externos, crea `~/.bashrc_nt`, por ejemplo:

```bash
[[ -r "$HOME/.bashrc" ]] && source "$HOME/.bashrc"
alias ll='ls -alF'
```

Nieves carga este archivo para cada comando externo y usa Bash solo para ese comando; el prompt, el historial y el editor siguen siendo de Nieves. Si el archivo no existe, se conserva `/bin/sh`; si da error al cargarse, ese comando también se ejecuta con `/bin/sh`. Para revertirlo, renombra o elimina `~/.bashrc_nt`.

## Módulos

Los comandos internos `icat` y `alias` están registrados en [modules/registry.c](../modules/registry.c). El registro relaciona cada nombre con su función y su descripción para `help` y el autocompletado. `icat` se implementa en [modules/icat/icat.c](../modules/icat/icat.c); `alias`, en [src/shell/aliases.c](../src/shell/aliases.c).

El registro y las fuentes se compilan junto con la shell mediante el [Makefile](../Makefile); no hay carga dinámica ni instalación de módulos en tiempo de ejecución. Para añadir un comando interno hay que implementar su función, declararla en [include/cmd.h](../include/cmd.h), registrarla y añadir su fuente al Makefile cuando corresponda.
