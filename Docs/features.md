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
profile -c trabajo
profile -e trabajo
profile -p main
profile -p default
profile -p config
```

`profile -l` muestra `default`, los perfiles guardados y `config` cuando existe el tema de usuario y se puede leer. `default` usa el tema incluido en el proyecto; `config` usa el tema de usuario y requiere que exista. `profile nombre` aplica el perfil a la ventana y la shell actuales, y lo recuerda para las próximas ventanas; `profile -p nombre` sigue siendo compatible. No modifica otras ventanas ya abiertas. Si se elimina el perfil seleccionado, Nieves avisa y vuelve a la prioridad sin selección. Si se cambia de perfil mientras Preferencias está abierta, cierra y vuelve a abrir esa ventana antes de guardar.

`profile -c nombre` crea y selecciona un perfil con la configuración actual de la ventana, incluido el fondo temporal, sin sobrescribir perfiles existentes. `profile -e nombre` abre un perfil guardado con `$VISUAL`, `$EDITOR` o `vi` y recarga el perfil si está seleccionado; no edita `default` ni `config`.

Los mismos argumentos de inicio funcionan con `./build/nieves-shell`. Los perfiles se guardan en `~/.config/nieves-terminal/profiles/` o en `$XDG_CONFIG_HOME/nieves-terminal/profiles/` cuando `XDG_CONFIG_HOME` es absoluto. El nombre admite letras ASCII, números, guiones y guiones bajos; `default` y `config` están reservados. Guardar no sobrescribe un perfil existente. Eliminar borra el archivo sin confirmación y no cambia ventanas ya abiertas. Cada perfil es un archivo `.conf` editable con los mismos ajustes que `theme.conf`. Un argumento `--profile` o la variable `NIEVES_PROFILE` reemplaza la selección recordada solo para esa instancia. Si se selecciona un perfil inexistente explícitamente, Nieves muestra un error.

Desde el menú del botón derecho, **Preferencias** permite editar el perfil seleccionado con una vista previa independiente. Si la ventana se abrió sin perfil, indica un nombre nuevo para crearlo. **Aplicar** guarda los ajustes y cambia la fuente y los colores de la terminal actual; **Restaurar** recupera los últimos valores aplicados y **Cancelar** descarta los cambios pendientes. El perfil se reescribe con las opciones admitidas, sin conservar comentarios. Los colores del prompt, sugerencias, módulos y `ls` se cargan al iniciar la shell, por lo que requieren abrir otra instancia con el perfil guardado; el tamaño configurado es el tamaño inicial de la ventana. No cambia la selección predeterminada de otras ventanas.

La pestaña **Terminal** permite ajustar `window_opacity`, `tab_opacity`, `tabbar_opacity` y `editor_opacity` entre 0 y 100. `window_opacity` afecta solo a la capa de fondo, nunca al texto ni a las decoraciones. Si no se especifica `tab_opacity`, se usa 0 con o sin imagen, dejando visible la capa de fondo; `tabbar_opacity` y `editor_opacity` predeterminan 60 y 70. Una `tab_opacity` explícita añade opacidad a la capa de la terminal y puede ocultar la transparencia de la ventana. Para recuperar el valor automático de `tab_opacity`, elimina esa clave del perfil. La vista previa se actualiza sin modificar la ventana hasta pulsar **Aplicar**.

`wallpaper_opacity` controla independientemente la opacidad de la imagen sobre el color de fondo, de 0 a 100; por defecto es 100. No modifica la opacidad del texto ni la del color de fondo. `wallpaper_dim` aplica un oscurecimiento adicional.

La pestaña **REST** permite personalizar los colores del editor y de las respuestas de `req`, y activar o desactivar el historial persistente con `req_history`. Las claves de color disponibles en el perfil son `req_method_color`, `req_url_color`, `req_variable_color`, `req_header_color`, `req_comment_color`, `req_separator_color`, `req_send_color`, `req_status_2xx_color`, `req_status_3xx_color`, `req_status_4xx_color`, `req_status_5xx_color`, `req_json_key_color`, `req_json_string_color`, `req_json_number_color` y `req_json_literal_color`. Una clave vacía conserva el valor predeterminado. Al aplicar un perfil se actualizan las pestañas REST abiertas. Consulta [Comandos](commands.md#req) para los límites de privacidad del historial.

### Colores de `ls`

Para GNU `ls`, `theme.conf` permite configurar `ls_color` (archivos normales), `ls_directory_color`, `ls_symlink_color`, `ls_broken_symlink_color`, `ls_executable_color`, `ls_archive_color` (archivos comprimidos y tar) y `ls_old_color` (archivos `.old`). `ls_file_color` también se acepta como alias de `ls_color`. Los valores vacíos conservan las reglas de `LS_COLORS` existentes; `ls_font_weight` aplica `normal` o `bold` a las reglas configuradas. Los colores se aplican al iniciar Nieves y solo se muestran cuando `ls` tiene habilitado el color, por ejemplo con `ls --color=auto` o un alias equivalente.

## Uso de la terminal

Al cerrar, la shell devuelve el código del último comando ejecutado, también con entrada redirigida. Las líneas vacías y `exit` sin argumentos conservan ese código; si no se ejecutó ningún comando, devuelve `0`.

El prompt muestra `usuario@equipo:directorio$` (o `#` como root), y abrevia el directorio personal como `~`. `user_section_color`, `host_section_color`, `arroba_section_color`, `directory_section_color` y `symbol_section_color` configuran cada parte por separado; `prompt_color` queda como color predeterminado para las partes no especificadas. `cd` cambia el directorio actual; sin argumentos, vuelve a `HOME`. `help` muestra los comandos internos disponibles y `exit` cierra la terminal. Los demás comandos se pasan a `/bin/sh`.

La barra de pestañas aparece también cuando solo hay una pestaña. `Ctrl+Shift+T` o el menú contextual abre otra; `Ctrl+Shift+N` abre una ventana nueva. Los botones de la barra también permiten abrir pestañas y ventanas. Cada pestaña tiene su propia shell, directorio, búsqueda e imágenes. La nueva sesión intenta partir del directorio de la shell activa; si no está disponible, utiliza el directorio de inicio de la aplicación. Las pestañas nuevas se seleccionan al abrirse y pueden reordenarse arrastrándolas. Al cerrar una pestaña se pide confirmación si hay un comando activo o no se puede comprobar su estado; en el prompt inactivo se cierra directamente. Al cerrar la ventana se aplica la misma comprobación a todas sus pestañas. Al salir de una shell solo se cierra su pestaña, o la ventana si era la última.

Con al menos dos pestañas, `Ctrl+Shift+E` mueve la pestaña activa a otro grupo y crea una división si es necesario. Con más de dos grupos, recorre los grupos según sus casillas, de arriba abajo y de izquierda a derecha. Se admiten hasta cuatro grupos en una cuadrícula de dos filas y dos columnas; al vaciar un grupo, su hermano ocupa el espacio liberado. La shell y sus procesos continúan al mover una pestaña. La pestaña activa del grupo sin foco aparece atenuada.

Al arrastrar una pestaña sobre un grupo de la misma ventana o de otra ventana de la misma instancia, las zonas disponibles permiten agregarla en el centro o dividir el grupo hacia uno de sus bordes. Las divisiones respetan el límite de dos filas y dos columnas y no permiten dividir un grupo con su propia última pestaña; con cuatro grupos solo se admite el centro. Las zonas aparecen y desaparecen con un fundido que respeta la configuración de animaciones de GTK. El menú contextual **Diseño** ofrece ocho disposiciones; requiere al menos una pestaña por grupo y conserva las pestañas al cambiar de disposición. Los divisores se arrastran con el ratón y un doble clic los centra; sus proporciones se mantienen al redimensionar la ventana.

El menú contextual de la pestaña ofrece **Mover a ventana nueva** y **Mover a** para elegir otra ventana abierta de la misma instancia. También se puede soltar fuera de las ventanas para crear una nueva; esta opción no está disponible si la pestaña es la única de su ventana. La nueva ventana hereda el perfil y las dimensiones de origen. En X11 se solicita su posición en el punto de soltado; en Wayland la posición la decide el compositor. Las instancias independientes no comparten pestañas.

En X11, **Abrir en ventana flotante** traslada la pestaña a una ventana pequeña que permanece encima de las demás. **Siempre encima** se puede alternar desde el menú de la pestaña o el botón de opciones de ventana; el título muestra `· encima` mientras esté activo. El estado no se guarda entre sesiones. También puedes iniciar una ventana con `nt --above` o aplicar la opción a la ventana que recibe una pestaña con `nt --tab directorio --above`. En Wayland estas opciones se ocultan y `--above` indica que se use el menú de ventana del compositor (`Alt+Espacio`).

El traslado conserva la sesión y sus procesos, así como la búsqueda y las imágenes de terminal, las notas y el vínculo entre el editor REST y sus respuestas. Si el origen queda vacío, se cierra sin pedir confirmación ni enviar señales a los procesos trasladados. La pestaña adopta el perfil visual de destino, mientras que los colores cargados por la shell, como los del prompt y los módulos, permanecen hasta iniciar otra shell. Los indicadores y las acciones de la pestaña usan su ventana actual.

Cada instancia mantiene un único socket privado en `$XDG_RUNTIME_DIR/nieves/app-<pid>.sock`, con credenciales verificadas mediante `SO_PEERCRED`. Cada terminal recibe un `NIEVES_TAB_ID` estable y `NIEVES_APP_SOCKET`; `NIEVES_IMAGE_SOCKET` apunta al mismo socket por compatibilidad. Así, `fnote`, `req -e` y las acciones gráficas de `mon` siguen llegando a la ventana actual incluso si se cierra la ventana de origen. Un ID de pestaña cerrada se rechaza. Si no puede crearse el socket privado, la aplicación no abre ventanas.

`pane_min_cols` y `pane_min_rows` configuran en `theme.conf` o en un perfil el tamaño mínimo de cada grupo, en columnas y filas equivalentes; sus valores predeterminados son 20 y 5. El mínimo depende de la fuente y el zoom e incluye la barra de pestañas. Las divisiones o diseños que no caben muestran un aviso y no se aplican.

Dentro de un repositorio Git, el prompt muestra la rama actual entre el directorio y el símbolo, por ejemplo `usuario@equipo:~/proyecto (main) $`. También funciona en subdirectorios, worktrees y submódulos. Con HEAD separado, incluso durante un rebase, muestra los primeros siete caracteres del commit. Si Git no está disponible o no hay repositorio, no se muestra ninguna rama.

`git_branch_color` (también `git_section_color`) configura el color de la rama y acepta nombres o `#RRGGBB`; si se omite, usa `prompt_color`. `git_branch_font_weight` acepta `normal` o `bold` y por defecto es `normal`. Con `git_show_dirty=true`, una estrella indica cambios preparados, sin preparar o archivos no rastreados; por defecto está desactivado porque consultar el estado puede ser lento en repositorios grandes. No se admite `git_branch_height`: VTE utiliza el mismo tamaño de fuente para todo el texto, configurado mediante `normal_text_font_size`.

Si la rama tiene upstream, el prompt muestra los commits pendientes de subir y bajar, por ejemplo `(main* ↑1 ↓2)`, y omite los contadores en cero. `git_show_ahead_behind=false` desactiva esta consulta; por defecto está activada. `git_ahead_color` y `git_behind_color` aceptan nombres o `#RRGGBB` y usan `git_branch_color` si se omiten. No se ejecuta `git fetch`: el indicador de bajada refleja el último fetch del usuario. Sin upstream o con HEAD separado no se muestran contadores. Las consultas Git comparten un plazo aproximado de 200 ms; las partes que no se completan a tiempo se omiten.

El prompt muestra los fallos, por ejemplo `[✗ 1]`, y añade la duración cuando alcanza el umbral, como en `[✗ 1 · 0.3s]`. Los comandos exitosos solo aparecen si alcanzan ese umbral, por ejemplo `[✓ 2.4s]`. Para tiempos largos se usan minutos y segundos o bien horas y minutos. Enter en una línea vacía borra el resultado anterior. Las señales observadas directamente se indican por nombre, como `[✗ INT]`; cuando una shell intermedia las convierte en un código de salida se muestra ese código.

`status_show` activa o desactiva el bloque (predeterminado: `true`); `status_ok_color` y `status_error_color` aceptan nombres o `#RRGGBB` (por defecto `green` y `red`). `status_min_duration` establece el umbral en segundos, admite decimales entre 0 y 1000000000 y vale `1` por defecto. Con `0` se muestra también la duración de los comandos rápidos.

Las pestañas muestran actividad y resultados pendientes mediante un indicador a la izquierda del título. `tab_indicators=false` lo oculta y `tab_indicator_animate=false` desactiva su animación. `tab_indicator_color` configura el color de actividad; si se omite, usa `normal_text_color`. Los resultados usan `status_ok_color` y `status_error_color`. Al volver a una pestaña con la ventana enfocada se limpian sus resultados y salida pendientes. La detección de actividad durante un redimensionado todavía tiene limitaciones.

La shell interactiva emite marcas OSC 133 y comunica el inicio y fin de sus propios comandos a la ventana. Las sesiones que no usan esta shell no registran comandos de esa forma, aunque pueden indicar salida nueva. Con al menos dos grupos, el menú contextual permite repetir el último comando terminado en una pestaña nueva del otro grupo, usando el directorio desde el que se ejecutó. No modifica la entrada de las terminales ya abiertas.

Las notificaciones y las acciones para enviar o buscar la salida de un bloque todavía no están implementadas: VTE no expone una detección fiable de pantalla alternativa y los límites de salida no están sincronizados con los eventos de la shell.

Para un comando nuevo, `fnote --run "comando"` muestra su salida y la guarda en una nota del directorio actual; `-c "nombre"` permite darle nombre y `--open` abre la captura en vivo. También se puede capturar stdin con una tubería. No captura retroactivamente la salida de comandos anteriores. Consulta [Comandos](commands.md#fnote) para el límite de tamaño y los detalles de captura.

En modo interactivo, el historial conserva los últimos 100 comandos en `~/.nieves_history`. Desde dos caracteres, sugiere el comando coincidente más reciente; el color y peso se configuran con `autocomplete_color` y `autocomplete_font_weight`. `Tab` completa alias de Nieves, comandos internos, ejecutables del `PATH` o rutas, escapando espacios y caracteres especiales según las comillas. Los alias recién creados o eliminados se reflejan inmediatamente. No se completan nombres con caracteres de control ni se interpretan expansiones de la shell durante la búsqueda.

### Atajos

| Tecla                       | Acción                                                                                             |
| --------------------------- | -------------------------------------------------------------------------------------------------- |
| `↑` / `↓`                   | Recorrer el historial de comandos.                                                                 |
| `←` / `→`                   | Mover el cursor; `→` al final acepta la sugerencia del historial.                                  |
| `Ctrl+←` / `Ctrl+→`         | Mover el cursor entre palabras separadas por espacios.                                             |
| `Home` / `Ctrl+A`           | Ir al inicio de la línea.                                                                          |
| `End` / `Ctrl+E`            | Ir al final de la línea.                                                                           |
| `Backspace` / `Delete`      | Borrar el carácter anterior / el carácter bajo el cursor.                                          |
| `Ctrl+U`                    | Borrar la línea.                                                                                   |
| `Ctrl+Retroceso`            | Borrar la palabra anterior.                                                                        |
| `Ctrl+Delete`               | Borrar los espacios y la palabra siguientes.                                                       |
| `Tab`                       | Completar; dos pulsaciones consecutivas muestran candidatos cuando no hay más prefijo común.       |
| `Ctrl+C`                    | Cancelar la línea o interrumpir el comando; en la ventana gráfica copia si hay texto seleccionado. |
| `Ctrl+D`                    | Cerrar la shell si la línea está vacía; en otro caso, borrar el carácter bajo el cursor.           |
| `Ctrl+L`                    | Limpiar la pantalla y volver a mostrar la línea actual.                                            |
| `Ctrl+Shift+C`              | Copiar el texto seleccionado en la ventana gráfica.                                                |
| `Ctrl+Shift+V`              | Pegar desde el portapapeles en la ventana gráfica.                                                 |
| `Ctrl++` / `Ctrl+-`         | Aumentar / reducir el tamaño de fuente de la pestaña actual.                                       |
| `Ctrl+Shift+F`              | Abrir la búsqueda en la ventana gráfica.                                                           |
| `Ctrl+Shift+T`              | Abrir una pestaña nueva.                                                                           |
| `Ctrl+Shift+N`              | Abrir una ventana nueva.                                                                           |
| `Ctrl+Shift+E`              | Mover la pestaña al grupo siguiente o crear una división.                                          |
| `Ctrl+Shift+←↑→↓`           | Cambiar el foco al grupo vecino en la dirección indicada.                                          |
| `Ctrl+Shift+Alt+←↑→↓`       | Mover la pestaña al grupo vecino o crear una división en esa dirección.                            |
| `Ctrl+W` / `Ctrl+Shift+W`   | Cerrar la pestaña; pedir confirmación si hay actividad o no se puede comprobar su estado.          |
| `Ctrl+RePág` / `Ctrl+AvPág` | Cambiar a la pestaña anterior / siguiente del grupo activo.                                        |
| `Enter` / `Shift+Enter`     | En la búsqueda, ir a la coincidencia siguiente / anterior.                                         |
| `Esc`                       | Cerrar la barra de búsqueda.                                                                       |

`Ctrl+Retroceso` depende de los códigos enviados por la terminal y puede coincidir con `Ctrl+H`. En otras terminales, `Ctrl+W` sigue borrando la palabra anterior; en la ventana gráfica cierra la pestaña, incluso dentro de aplicaciones interactivas.

`Ctrl+V` no pega en las pestañas de terminal y se deja disponible para las aplicaciones de terminal; en las notas pega texto. El zoom es independiente para cada pestaña de terminal y no modifica el perfil guardado.

La búsqueda es literal y sensible a mayúsculas; recorre el contenido visible y el historial de la terminal y continúa desde el otro extremo al llegar al límite. El menú del botón derecho ofrece copiar, pegar, seleccionar todo, buscar y cerrar. En el prompt, el texto pegado no se ejecuta hasta pulsar `Enter`; los saltos de línea y tabulaciones interiores se convierten en espacios.

### Rutas y enlaces

Con `Ctrl+clic`, los enlaces HTTP y HTTPS solicitan confirmación antes de abrirse en el navegador. Las direcciones IPv4 sin esquema, con o sin puerto, se abren como HTTP tras la misma confirmación. También se reconocen hipervínculos OSC 8, pero no se abren otros esquemas.

Las rutas reconocidas, como `src/main.c:42`, se resuelven desde el directorio actual de la shell de esa pestaña. Se abre la carpeta de la ruta en el gestor de archivos predeterminado; si no está disponible o falla, se abre una pestaña en esa carpeta. Los sufijos numéricos de línea y columna se usan para localizar el archivo, pero no se abre un editor ni se ejecuta el archivo. Las rutas con espacios no se reconocen completas.

### Imágenes con `icat`

Dentro de Nieves, `icat` muestra una imagen a partir de su ruta:

```sh
icat include/imgs/animal.jpg
icat "mis imágenes/foto.png"
```

Acepta una ruta por ejecución y formatos que GdkPixbuf pueda decodificar, como PNG, JPEG y WebP. `icat -w ANCHO` o `icat --width ANCHO` ajusta el ancho; `icat -H ALTO` o `icat --height ALTO` ajusta el alto. Con solo una dimensión se conserva la proporción y con ambas se usa el tamaño indicado, limitado por el espacio disponible. Sin dimensiones, en la ventana gráfica se aplica un máximo de 320 × 240 píxeles. La imagen aparece entre el comando y el siguiente prompt. Las imágenes se ocultan temporalmente mientras se ejecuta cualquier comando externo y se restauran al terminar, para que no cubran aplicaciones como `htop`. `clear` elimina las imágenes visibles.

Al ejecutar `nieves-shell` en otra terminal, `icat` utiliza una representación de color compatible con terminales de texto. La salida debe ser una terminal interactiva; no se puede redirigir a un archivo o tubería.

### Monitor del sistema

`mon` muestra un resumen de CPU, RAM, GPU y sistema. `mon cpu` detalla cada hilo lógico; `mon gpu` muestra todas las GPU detectadas; `mon mm` incluye RAM, swap y VRAM AMD; `mon proc` abre la vista completa de procesos; y `mon -t N` o `mon --top N` muestra los procesos con más uso de CPU (10 si se omite `N`). `mon -h` muestra la ayuda. El porcentaje de un proceso se calcula respecto a un núcleo y puede superar el 100 %.

La interfaz de `mon` está en inglés por defecto; sus etiquetas principales, ayuda y mensajes de acciones se mantienen en [modules/mon/lang/en.h](../modules/mon/lang/en.h). Las ayudas y los textos de las vistas nuevas admiten traducciones parciales mediante un archivo INI, como se explica en [Comandos](commands.md#mon).

En una terminal, `mon` usa una pantalla alternativa y actualiza cada segundo. `q` o `Ctrl+C` salen y restauran la pantalla y el modo de entrada; `Esc` primero quita la selección de columna o proceso y, si no hay selección, sale. `Espacio` pausa o reanuda; `c`, `m`, `g` y `p` abren los paneles de CPU, memoria, GPU y procesos, y la misma tecla vuelve al resumen. `d` alterna la tabla normal y detallada; `k` muestra u oculta los hilos del kernel; `+` y `-` cambian el intervalo entre 0,5 y 5 segundos. Desde 120 columnas, el resumen muestra CPU junto a memoria y GPU y reserva el resto del alto para procesos; en terminales más estrechas conserva la disposición compacta. `mon -1`, o cualquier salida redirigida, imprime una única muestra sin secuencias de control y termina.

En la tabla de procesos, `Tab` empieza por PID y después de `COMMAND` selecciona el primer proceso visible; otro `Tab` vuelve a PID y `Shift+Tab` desde un proceso vuelve a `COMMAND`. `←` y `→` recorren las columnas sin vuelta y seleccionan inicialmente la columna de orden actual. `Enter` ordena por la columna seleccionada y vuelve a invertir el sentido si ya estaba ordenada por ella; también se puede hacer clic izquierdo en un encabezado. El orden inicial es CPU descendente, y los empates se resuelven por PID ascendente. Un clic en una fila o `↑` y `↓` seleccionan procesos, tanto en vivo como en pausa. La selección sigue al PID y a su identidad de inicio; si termina, queda en gris hasta cambiar de selección. `mon -t N` mantiene el límite solicitado. Con el ratón activado, usa `Shift` y arrastra para seleccionar texto en VTE.

Con un proceso seleccionado, `Enter` abre o cierra sus detalles; `Esc` también los cierra. Se muestran el comando completo, `cwd`, ejecutable y hora de inicio cuando están disponibles. `RePág` y `AvPág` desplazan los detalles largos. Mientras están abiertos, se conserva el orden de las filas y las métricas siguen actualizándose en vivo.

En los detalles, `Ctrl+A` abre la carpeta del ejecutable en el gestor de archivos predeterminado y `Ctrl+G` abre el directorio de trabajo (`cwd`) en una pestaña nueva de Nieves, sin cerrar `mon`. `Ctrl+G` solo está disponible dentro de la ventana de Nieves; las rutas inaccesibles o los procesos terminados se notifican. Se comprueba la identidad del proceso al leer la ruta; si falla el inicio de la shell, el error aparece en la pestaña nueva.

`Ctrl+T` solicita finalizar (`SIGTERM`) y `Ctrl+K` solicita forzar (`SIGKILL`); ambos requieren confirmar con `y` o cancelar con `n` o `Esc`. También se acepta `s` por compatibilidad. `Ctrl+S` pausa o reanuda el proceso (`SIGSTOP`/`SIGCONT`). Antes de enviar una señal se comprueba la identidad del proceso y se usa una referencia Linux `pidfd`; si no está disponible, no se envía la señal. PID 1 y la propia shell están protegidos, y se informan los errores de permisos. `Ctrl+X` copia el comando con sus argumentos entrecomillados y `Ctrl+Y` copia el PID; se usa `Ctrl+X` porque `Ctrl+C` sigue saliendo de `mon`. La ventana de Nieves usa el portapapeles nativo; en otras terminales se requiere `wl-copy`, `xclip` o `xsel`, y se avisa si no hay ninguna herramienta disponible.

Los datos se leen de `/proc` y `/sys`; las métricas no disponibles se omiten. Se muestran el historial de CPU con bloques por muestra, los núcleos P/E en procesadores híbridos compatibles, la frecuencia media, el pico y el máximo de hardware, la temperatura de CPU disponible, la carga, la caché y las baterías detectadas. Los datos de GPU y batería dependen de los sensores expuestos por el sistema. El uso pasa al color de aviso por encima del 60 % y al crítico por encima del 85 %; la temperatura pasa al de aviso desde 75 °C y al crítico por encima de 85 °C. `mon_label_color`, `mon_ok_color`, `mon_warn_color` y `mon_crit_color` configuran los colores de las etiquetas y de los niveles de uso.

La tabla muestra el usuario, el nombre, el uso de CPU y RAM, los hilos, los hijos y el comando con sus argumentos. En detalle incluye tiempo de CPU acumulado, prioridad, _nice_, memoria virtual, residente y compartida, estado y puertos; `R` aparece en verde, `D` en rojo y `Z` en gris. `PORTS` muestra los puertos TCP en escucha y los UDP del proceso y sus descendientes; `u` indica UDP, `*` un descendiente y `?` datos inaccesibles. Los detalles expandidos muestran cada dirección y protocolo por separado, sin repetir entradas idénticas del mismo proceso. Al ordenar por `PORTS`, se conserva el orden anterior hasta completar el primer barrido. El tiempo suma los tiempos de usuario y sistema. Si el comando está vacío se muestra el nombre entre corchetes. La barra de CPU se limita al 100 %, pero la cifra puede superarlo.

### Notas del proyecto

`fnote` abre una nota nueva para el directorio actual; `fnote -l` enumera las notas guardadas y `fnote -e NOMBRE|N` abre una existente. `fnote -i NOMBRE|N` muestra su contenido y `fnote -rm NOMBRE|N` la elimina tras confirmar. `fnote -f "texto"` o `fnote --find "texto"` busca literalmente en las notas guardadas y muestra el número de nota, la línea y un fragmento; la búsqueda distingue mayúsculas. `fnote -h` muestra la ayuda. Las notas son texto UTF-8 y cada captura está limitada a 10 MB; en el editor, `Ctrl+V` pega sin ejecutar texto, `Ctrl+S` guarda y `Ctrl+F` busca. El punto en la pestaña indica cambios sin guardar.

Por defecto, la nota se abre en el grupo derecho y crea la división si es necesario. Para abrirla en el grupo activo o cambiar el directorio base de guardado, se pueden configurar estas opciones en `$XDG_CONFIG_HOME/nieves-terminal/nieves.conf` (o `~/.config/nieves-terminal/nieves.conf` si `XDG_CONFIG_HOME` no es absoluto):

```ini
fnote_open = tab
fnote_dir = /ruta/absoluta/para/notas
```

`fnote_open` acepta `split` (por defecto) o `tab`. La raíz de notas es `<Escritorio>/fnote/`, o exactamente `fnote_dir` si se configura. Las notas se guardan en `<raíz>/<proyecto>/<nombre>-<milisegundos Unix>.md`: el proyecto es el nombre de la raíz Git o, fuera de un repositorio, el del directorio actual. Un encabezado conserva la ruta completa para separar proyectos con el mismo nombre. Repetir un nombre crea otra versión; el listado las agrupa y las operaciones por nombre seleccionan la más reciente. Las notas de las antiguas carpetas `<proyecto>-fnote` se incluyen en el listado y permanecen en su ubicación original, sin migración automática.

Los cambios se guardan automáticamente como borrador aproximadamente cada dos segundos en `$XDG_CACHE_HOME/nieves-terminal/fnote/` o `~/.cache/nieves-terminal/fnote/`. Al abrir una ventana se ofrece recuperar los borradores huérfanos; los de otras instancias activas no se tocan. Una nota recuperada se guarda como archivo nuevo. Al cerrar una nota modificada se puede guardar, descartar o cancelar; el cierre de ventana reúne las notas pendientes en un único diálogo.

Fuera de la ventana de Nieves, `fnote` abre un borrador con `$EDITOR` o `nano`, y muestra su ruta al cerrar el editor. Ese borrador se puede recuperar después desde la ventana; no se convierte automáticamente en una nota definitiva. `fnote -e N` abre el archivo guardado directamente en el editor externo.

### Alias de Nieves

```sh
alias -c "ll" "ls -la" "Listar archivos"
alias -ev "ll" "ls -lh"
alias -ed "ll" "Listado detallado"
alias -l
alias -i "ll"
alias -rm "ll"
```

`-c` crea el alias y requiere `--force` para reemplazar uno existente; la descripción es opcional. `-ev` cambia solo el comando y `-ed` solo la descripción. Los nombres admiten hasta 64 letras ASCII, números, guiones y guiones bajos, excepto los nombres de comandos internos reservados. Los alias se expanden al escribir su nombre como primera palabra, aceptan argumentos adicionales y pueden encadenarse; se rechazan los ciclos. Los que apuntan a `cd` o `icat` admiten sus argumentos habituales, pero los operadores de shell compuestos deben ejecutarse como comandos externos. Los valores se interpretan como comandos únicamente al invocar el alias.

Se guardan en `$XDG_CONFIG_HOME/nieves-terminal/aliases.conf` cuando `XDG_CONFIG_HOME` es absoluto, o en `~/.config/nieves-terminal/aliases.conf` en otro caso. Los cambios se guardan de forma atómica y están disponibles en otras instancias. Estos alias tienen prioridad sobre los de Bash con el mismo nombre y no modifican `~/.bashrc_nt`; la gestión mediante `alias` muestra solo los de Nieves.

### Configuración de Bash

Para habilitar alias, funciones y variables de Bash en comandos externos, crea `~/.bashrc_nt`, por ejemplo:

```bash
[[ -r "$HOME/.bashrc" ]] && source "$HOME/.bashrc"
alias ll='ls -alF'
```

Nieves carga este archivo para cada comando externo y usa Bash solo para ese comando; el prompt, el historial y el editor siguen siendo de Nieves. Si el archivo no existe, se conserva `/bin/sh`; si da error al cargarse, ese comando también se ejecuta con `/bin/sh`. Para revertirlo, renombra o elimina `~/.bashrc_nt`.

La carga de `~/.bashrc_nt` ocurre antes de ejecutar el comando, por lo que un `~/.bashrc` con inicializaciones lentas puede retrasar incluso un `cat` pequeño. El `time` del comando no incluye esa carga. Para reducir la espera, puedes cargar solo lo que necesites, por ejemplo:

```bash
[[ -r "$HOME/.bash_aliases" ]] && source "$HOME/.bash_aliases"
alias ll='ls -alF'
```

Esta alternativa no carga las funciones ni variables definidas exclusivamente en `~/.bashrc`; añádelas explícitamente a `~/.bashrc_nt` si las necesitas. Los comandos heredan las variables exportadas por el proceso que inicia Nieves.

## Módulos

Los comandos internos `icat`, `preview`, `alias`, `mon`, `killport`, `fnote`, `pinfo`, `req`, `ts`, `todo` y `wallpaper` están registrados en [modules/registry.c](../modules/registry.c). El registro relaciona cada nombre con su función y su descripción para `help` y el autocompletado. `icat` se implementa en [modules/icat/icat.c](../modules/icat/icat.c), `alias` en [src/shell/aliases.c](../src/shell/aliases.c) y `mon` en [modules/mon/mon.c](../modules/mon/mon.c).

El registro y las fuentes se compilan junto con la shell mediante el [Makefile](../Makefile); no hay carga dinámica ni instalación de módulos en tiempo de ejecución. Para añadir un comando interno hay que implementar su función, declararla en [include/cmd.h](../include/cmd.h), registrarla y añadir su fuente al Makefile cuando corresponda.

La shell también despacha `nex` e `iav`, implementados en Python en [modules/fm](../modules/fm) y [modules/iav](../modules/iav). Nex inicia `iav` como proceso embebido para reproducir medios; en una ventana de Nieves, los fotogramas se entregan a la GUI mediante el socket privado de la pestaña. Sus opciones y controles se describen en [Comandos](commands.md#iav).
