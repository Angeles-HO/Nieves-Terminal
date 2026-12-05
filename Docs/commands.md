# Comandos

Esta guía recoge los comandos propios de la shell de Nieves Terminal. Los demás comandos, como `ls` o `git`, se ejecutan mediante `/bin/sh` o, si está configurado, Bash con `~/.bashrc_nt`; sus opciones dependen de cada programa.

## Opciones reservadas

Las opciones reservadas tienen el mismo significado en todos los comandos; cuando no están disponibles se rechazan. Las demás opciones cortas tienen un equivalente largo propio del comando. Las operaciones forzadas, masivas o difíciles de deshacer usan solamente opciones largas. La eliminación individual conserva `-rm` por compatibilidad con el contrato de comandos.

| Corta | Larga       | Significado                |
| ----- | ----------- | -------------------------- |
| `-h`  | `--help`    | Ayuda                      |
| `-l`  | `--list`    | Listar                     |
| `-i`  | `--info`    | Ver detalle                |
| `-c`  | `--create`  | Crear                      |
| `-e`  | `--edit`    | Abrir en editor            |
| `-rm` | `--remove`  | Eliminar                   |
| `-f`  | `--find`    | Buscar texto               |
| `-o`  | `--output`  | Escribir salida en archivo |
| `-n`  | `--count`   | Cantidad                   |
| `-y`  | `--yes`     | No pedir confirmación      |
| `-v`  | `--verbose` | Más detalle                |
| —     | `--force`   | Sobrescribir o forzar      |
| —     | `--json`    | Salida estructurada        |

Cada comando propio admite `-h` y `--help` para mostrar su ayuda en inglés. Los textos se mantienen en archivos INI independientes en `lang/en/`, por ejemplo [fnote.ini](../lang/en/fnote.ini), y se instalan junto a la shell; todavía no hay selector de idioma. Esta separación cubre las ayudas, no todos los mensajes ni la salida de los comandos.

Los comandos `todo`, `mon`, `pinfo` y las peticiones directas de `req` implementan `--json`. Con esta opción se escribe un único objeto JSON en stdout, sin colores ni bytes de escape de terminal, incluso en una TTY. La raíz incluye `version: 1`. Un fallo incluye `error` y `code`, igual al código de salida; puede incluir también resultados parciales:

```json
{ "version": 1, "error": "Invalid arguments", "code": 2 }
```

Los errores de sintaxis de la shell anteriores al despacho del comando, como comillas sin cerrar, no llegan al módulo y no usan este formato.

## Cambios de interfaz

Las formas retiradas devuelven el código 2 e indican su sustitución, sin aplicar cambios:

| Antes                                         | Ahora                                                                        |
| --------------------------------------------- | ---------------------------------------------------------------------------- |
| `profile -d`                                  | `profile default`                                                            |
| `req -s MÉTODO URL`                           | `req MÉTODO URL`; en el historial sigue disponible `req -l ID -s` o `--send` |
| `icat -h ALTO RUTA`                           | `icat -H ALTO RUTA` o `--height`                                             |
| `pinfo -l DIR`                                | `pinfo -v DIR`; `-l` ahora lista reglas                                      |
| `z -o N`                                      | `z N`                                                                        |
| `todo -d N`                                   | `todo -rm N` o `--remove`                                                    |
| `wallpaper -c` o `--clear`                    | `wallpaper -rm` o `--remove`                                                 |
| `wallpaper -o N`                              | `wallpaper --opacity N`                                                      |
| `wallpaper -fill`, `-fit`, `-center`, `-tile` | `wallpaper -m MODO` o `--mode MODO`                                          |
| `mon -h -n` o `mon --help -n`                 | `mon --keys`                                                                 |

Para reemplazar un alias existente con `alias -c`, añade `--force`.

## Funciones implementadas

### Monitoreo

- [`mon port`](#mon) - puertos, proceso dueño y tráfico TCP aproximado por puerto; contadores UDP no disponibles
- [`mon net`](#mon) - interfaces, ancho de banda, conexiones TCP establecidas y errores
- [`mon disk`](#mon) - I/O por disco, uso, inodos y latencia
- [`mon temp`](#mon) - sensores, temperatura, batería y ventiladores

### Seguridad y protección

- [`killport`](#killport) - envía SIGTERM al dueño identificable de un puerto, con confirmación

### Comandos existentes

- [`alias -e`](#alias) - edita el comando de un alias en `$EDITOR`

## Comandos básicos

| Comando                  | Descripción                                            |
| ------------------------ | ------------------------------------------------------ |
| `help`                   | Muestra la ayuda y los módulos disponibles.            |
| `exit`                   | Cierra la sesión de la shell.                          |
| `reload` o `nt --reload` | Reinicia la ventana de Nieves en el directorio actual. |

`cd` admite rutas relativas o absolutas y `~`; usa comillas para rutas con espacios. Al cerrar, la shell devuelve el estado del último comando ejecutado; si no se ejecutó ninguno, devuelve `0`. Las líneas vacías y `exit` no cambian ese estado.

El indicador del prompt corresponde al comando anterior, no al que se está escribiendo. Las tuberías y redirecciones admiten comandos internos, por ejemplo `ts 0 | cat` o `mon --json | jq .`. Como en `/bin/sh`, el resultado de una tubería es el de su última etapa; un fallo anterior puede quedar oculto. Las etapas se ejecutan en procesos separados: `cd`, `z` y los cambios de tema dentro de una tubería no modifican la shell padre, aunque operaciones persistentes como guardar un alias sí afectan a sus archivos.

Después de compilar, `reload` o `nt --reload` inicia los ejecutables actualizados y cierra la ventana anterior. Solo funciona dentro de Nieves y requiere que la ventana tenga una sola pestaña y ningún proceso activo, para evitar perder otras sesiones o trabajos. Si el arranque falla, la ventana actual permanece abierta. El contenido y el historial visible de la terminal no se conservan; el historial guardado de comandos sí.

Los comandos que interactúan con la ventana de Nieves usan `NIEVES_APP_SOCKET` y el `NIEVES_TAB_ID` de su terminal. Si se mueve la pestaña a otra ventana de la misma instancia, `fnote --open`, `req -e` y `Ctrl+G` de `mon` actúan en la ventana actual, aunque se cierre la original. El socket es privado y se comprueban las credenciales del cliente; una pestaña cerrada ya no acepta peticiones. `NIEVES_IMAGE_SOCKET` es un alias de compatibilidad para el mismo socket. Consulta [Características](features.md#uso-de-la-terminal) para los controles de traslado.

## z

La shell registra los cambios de directorio interactivos exitosos hechos con `cd ruta` y los saltos exitosos con `z`, junto con la fecha. `z -l` lista el historial ordenado por frecuencia, indicando por separado el número de entrada y las visitas. `z 1h` o `z -l 1h` filtra la última hora; también admite minutos (`m`), días (`d`) o semanas (`w`), aunque solo se conservan las últimas 24 horas.

En una terminal, `z` sin argumentos muestra el selector de directorios: ↑ y ↓ recorren la lista, Enter abre el seleccionado en el administrador de archivos sin cerrar el selector ni cambiar la ruta de la terminal, y `q` o Esc salen. Escribir un número y pulsar Enter cambia la ruta de la terminal a esa entrada y cierra el selector. `z número` también cambia la ruta a la entrada indicada en la última lista, sin abrir el administrador de archivos. Si la entrada o la salida no son una terminal, `z` muestra la lista sin esperar teclas. `z --interactive` sigue disponible para solicitar explícitamente el selector.

`z 1` cambia al primer directorio de la última lista mostrada, incluso si era una lista filtrada, siempre que tenga alguna visita vigente. Antes de mostrar una lista, el número se aplica al historial completo. `z texto` cambia al directorio existente más frecuente que coincida de forma difusa; usa `z -- 123` para buscar texto numérico o `z -- -texto` para texto que empiece por `-`. El salto todavía usa frecuencia, no una puntuación de frecency. Consulta `z -h` o `z --help` para ver la ayuda.

Las visitas se guardan en `$XDG_STATE_HOME/nieves-terminal/directories`, o en `~/.local/state/nieves-terminal/directories`, con permisos `0600`. Al ejecutar `z` se eliminan del archivo las visitas con más de 24 horas; no hay limpieza en segundo plano ni un límite de cantidad. El registro contiene rutas y fechas y puede eliminarse si no se desea conservarlo. No registra `cd` sin argumento ni `cd` no interactivos; los saltos exitosos con `z` sí se registran también en modo no interactivo.

## nex · Nex

`nex [DIR]` abre Nex en la carpeta indicada o en la actual. Usá las flechas para navegar, `/` para filtrar, `.` para los ocultos, `i` para metadatos y `?` para las teclas disponibles. `o` abre el gestor gráfico; `e` y `E` usan el editor externo. Nex no ejecuta el archivo seleccionado.

`Ctrl+X` abre o cierra una consola rápida debajo de los directorios. `Tab` alterna entre la lista y la consola; también se puede elegir el panel con el mouse. `Re Pág` y `Av Pág`, o la rueda sobre el panel, desplazan la salida. La consola conserva la carpeta que estaba abierta al iniciarla, aunque se navegue en Nex; al cerrarla y abrirla de nuevo toma la carpeta actual. Ejecuta cada comando con `/bin/sh`, captura su salida y errores, y admite tuberías y redirecciones. No es una terminal interactiva: no admite programas que requieran entrada interactiva y un `cd` solo afecta al comando en el que aparece. Al cerrar el panel se termina el comando activo.

En la lista, Enter o → abre la carpeta o enfoca el contenido del archivo. En el archivo, ↑/↓ y RePág/AvPág desplazan verticalmente; ←/→ desplazan horizontalmente, Inicio/Fin van a los extremos y `g`/`G` a la primera/última línea. `w` alterna el ajuste de línea y Esc vuelve a la lista. Al mantener ←, el desplazamiento se detiene en la primera columna; soltá y pulsá otra vez para volver a la lista. La rueda desplaza verticalmente y Shift+rueda horizontalmente. `nex_key_release_ms=0` en `nieves.conf` calcula la pausa desde el retardo del teclado; un entero positivo configura la pausa en milisegundos.

Nex abre los archivos en un editor externo. Se usa `editor_command`, después `$VISUAL` y después `$EDITOR`; `editor_command` admite `{file}` y `{line}`. Si no hay ninguno configurado, Nex muestra su vista previa de solo lectura y un aviso. Con `a` se puede elegir una aplicación registrada para el archivo.

El editor integrado de `fnote -e` y REST analiza los archivos fuera del hilo gráfico y carga una copia validada con ajuste por carácter. `editor_max_size=2MB` y `editor_max_line=5000` pueden reducir los límites de apertura, pero no aumentarlos: el máximo integrado es de 2 MiB y 5000 caracteres por línea. El tamaño admite sufijos `B`, `KB` y `MB` basados en 1024. Los archivos que superan los límites, contienen NUL o no son UTF-8 usan el editor externo o una vista previa de solo lectura. El resaltado se desactiva para archivos de más de 512 KiB o líneas de más de 1000 caracteres. Al editar o pegar también se respetan los límites máximos de 2 MiB y 5000 caracteres por línea.

El pie ofrece accesos clicables: `o` muestra la selección en el explorador, `e` la edita, `a` permite elegir una aplicación registrada para su tipo y `x` usa la predeterminada. Un clic selecciona una entrada; doble clic la abre o enfoca su vista previa. Ctrl+clic equivale a `o` y usa la ruta completa, incluso si el nombre se muestra recortado. Los accesos laterales navegan con un solo clic. `/` filtra por subcadena sin distinguir mayúsculas; Enter mantiene el filtro y Esc lo cancela mientras se edita. `s` abre las opciones de orden por nombre, tamaño, fecha o extensión; las flechas desplazan las opciones cuando no caben. Carpetas y archivos ocultos se mantienen en grupos separados. `nex_sort=name|size|date|extension` define el orden inicial y `nex_sort_headers=false` desactiva los separadores de extensión en `nieves.conf`.

En la shell interactiva de Nieves, `q` sale en la carpeta actual y `Q` sale sin cambiarla. `Ctrl+C` interrumpe Nex sin cerrar la terminal ni cambiar la carpeta de la shell; devuelve el código 130 y termina cualquier comando activo de la consola rápida. El ejecutable independiente `nex` no puede cambiar la ruta de su shell padre. `nex --pick` escribe solo la ruta elegida en la salida estándar; si se cancela devuelve 130. Se admiten también `--hidden` y `--no-preview`.

El tema acepta `nex_icons=auto|nerd|unicode|none`. En `auto` (por defecto), Nex usa Nerd si `NIEVES_NERD_ICONS=1`; en caso contrario usa Unicode. Nieves carga la fuente de símbolos para su propio proceso, sin cambiar la fuente del perfil ni instalar fuentes del sistema. `none` elimina los iconos de las entradas tanto en la lista como en la vista previa. Se sigue leyendo `fm_icons` en perfiles antiguos; si ambas claves aparecen en el mismo archivo, prevalece `nex_icons`.

Para usar Nerd explícitamente en otra terminal, instalá la fuente para tu usuario y elegí `nex_icons=nerd` en el tema. Con la instalación local por defecto:

```sh
install -Dm644 ~/.local/share/nieves-terminal/fonts/SymbolsNerdFontMono-Regular.ttf ~/.local/share/fonts/SymbolsNerdFontMono-Regular.ttf
fc-cache ~/.local/share/fonts
```

Reiniciá la otra terminal y habilitá la fuente como respaldo si su configuración lo requiere. Los colores son los de `ls_*` y la paleta JSON de `req`. Las reglas locales de `$XDG_CONFIG_HOME/nieves-terminal/fm/icons.ini` sobrescriben las del paquete por clave. Las preferencias (`fm_quit_cd`, `fm_show_hidden`, `fm_metadata`, `fm_preview`, `fm_date`, `fm_sort` y `editor_command`) van en `nieves.conf`. Para usar un IDE, por ejemplo, `editor_command=code -g {file}:{line}`.

## iav

`iav ARCHIVO` reproduce audio o video en una terminal interactiva. `iav -i ARCHIVO` inspecciona el archivo sin reproducirlo; añade `--json` para obtener los metadatos estructurados. `-w ANCHO` y `-H ALTO` limitan las dimensiones del video. `--start TIEMPO` acepta segundos, `M:SS` o `H:MM:SS`; `--volume N`, `--mute`, `--loop` y `--no-video` ajustan la reproducción inicial.

Espacio o `k` alterna pausa; las flechas izquierda y derecha buscan cinco segundos, `j` y `l` buscan diez, arriba y abajo cambian el volumen y `m` silencia. Los números buscan por décimas; `n` y `N` avanzan o retroceden entre medios del mismo tipo. `q` o Esc detiene la reproducción. La barra admite clic y arrastre para buscar y rueda para el volumen.

En `$XDG_CONFIG_HOME/nieves-terminal/nieves.conf` (o `~/.config/nieves-terminal/nieves.conf`) `iav_show_previous=true` muestra el botón anterior e `iav_autoplay_next=true` reproduce el siguiente al terminar. Ambos están desactivados por defecto. En Nex, los vecinos siguen el orden y filtro visibles; en `iav` independiente siguen el orden natural del directorio.

## preview

`preview ARCHIVO` muestra una imagen o la primera página de un PDF. Para PDF requiere `pdftoppm` de Poppler; la página se convierte en un directorio temporal privado y se muestra mediante `icat`. Usa `preview -- ARCHIVO` para rutas que comienzan con `-`. Fuera de una terminal interactiva no se muestra la imagen.

## alias

Administra alias propios de Nieves. `COMANDO` es el texto que se ejecutará al invocar el alias; `DESCRIPCIÓN` es opcional al crearlo.

| Comando                                 | Descripción                                    |
| --------------------------------------- | ---------------------------------------------- |
| `alias -c NOMBRE COMANDO [DESCRIPCIÓN]` | Crea un alias; `--force` permite reemplazarlo. |
| `alias -e NOMBRE`                       | Edita el comando con `$EDITOR`.                |
| `alias -ev NOMBRE COMANDO`              | Cambia el comando de un alias existente.       |
| `alias -ed NOMBRE DESCRIPCIÓN`          | Cambia su descripción.                         |
| `alias -rm NOMBRE`                      | Elimina el alias.                              |
| `alias -l`                              | Lista los alias de Nieves.                     |
| `alias -i NOMBRE`                       | Muestra los datos de un alias.                 |

Los nombres admiten hasta 64 letras ASCII, números, guiones y guiones bajos; los nombres de comandos internos están reservados. Los alias aceptan argumentos adicionales y pueden encadenarse, pero no formar ciclos. Entrecomilla comandos y descripciones con espacios:

```sh
alias -c ll "ls -la" "Listar archivos"
ll /tmp
alias -i ll
```

Los alias de Nieves son independientes de los de Bash y se guardan en la configuración del usuario. Hay más detalles en [Características](features.md#alias-de-nieves).

`alias -e NOMBRE` abre el comando actual en `$EDITOR` (o `vi` si no está definido). Guarda una sola línea no vacía; la descripción se conserva. Si el editor falla o el comando cambia mientras se edita, la edición no se guarda.

## pinfo

Detecta JHipster, Maven, Gradle, Node.js, React, Angular, Spring Boot en Maven, Python, Make/CMake y Docker Compose mediante reglas INI. Agrupa los resultados por directorio de proyecto y muestra las versiones encontradas sin ejecutar scripts del proyecto.

El informe de texto identifica cada proyecto por nombre y raíz relativa. Muestra solo las categorías con hallazgos; Node.js y Python aparecen en runtime, y las declaraciones dentro de `.devcontainer` pertenecen al entorno de desarrollo del proyecto padre. Agrupa las filas con el mismo componente, versión y tipo; `-v` conserva todas sus evidencias. Las columnas indican componente, versión y tipo: `DECLARED` corresponde a una declaración, `DEFAULT` a un valor predeterminado, `WRAPPER` a un wrapper y `EFFECTIVE` a un valor marcado así por la regla. Ninguno verifica la herramienta instalada; `—` indica que no se extrajo una versión. El requisito de JDK es un rango derivado, no una prueba del entorno.

La validación de dependencias permanece en `PENDING`. Los estados `DETECTED` (encontrado en el entorno), `VALID` (compatibilidad comprobada) y `MISSING` (ausencia comprobada) se reservan para verificaciones reales; no se infieren de archivos. El resumen cuenta detecciones, no archivos únicos: un mismo manifiesto puede declarar varias tecnologías. La paleta Obsidian Mono solo se usa en una terminal con color y se desactiva con `NO_COLOR`. Para automatización, usar `--json`; para ubicar la declaración, `-v`.

```text
pinfo [DIR]                    Detecta archivos en el directorio actual o en DIR.
pinfo -v|--verbose [DIR]       Muestra archivo y línea de las evidencias y copias idénticas.
pinfo -l|--list [--json]       Lista las reglas cargadas y su origen.
pinfo --json [DIR]             Devuelve un objeto JSON con las detecciones.
pinfo --depth N [DIR]          Busca hasta N niveles de subdirectorios (0 a 64; por defecto 1).
pinfo -i|--info REGLA          Muestra una regla disponible.
pinfo -h|--help                Muestra la ayuda.
```

Las reglas incluidas se instalan en `share/nieves-terminal/pinfo/`; las de `$XDG_CONFIG_HOME/nieves-terminal/pinfo/` o `~/.config/nieves-terminal/pinfo/` pueden reemplazarlas por `id`. En `[rule]`, `detect` acepta nombres o patrones de archivo separados por `;`, sin rutas. `json_has` exige al menos una propiedad JSON de texto, `json_object` requiere un objeto y `json_version` extrae una versión declarada sin exigir su presencia. `xml_maven` comprueba coordenadas Maven y `xml_version_property` permite avisar si una propiedad local difiere de la versión encontrada.

En `[extract]`, cada clave tiene la forma `nombre.tipo`, donde `tipo` es `declared`, `default`, `wrapper` o `effective`. El valor es una cadena de extractores separados por `|`; se usa el primer resultado encontrado. Una cadena JSON vacía cuenta como valor explícito y no recurre al siguiente extractor:

| Extractor                   | Selección                                                                                            |
| --------------------------- | ---------------------------------------------------------------------------------------------------- |
| `xml:ARCHIVO:RUTA`          | Ruta absoluta de elementos, con `//` y predicados como `plugin[artifactId='maven-compiler-plugin']`. |
| `json:ARCHIVO:ruta.a.campo` | Campo JSON escalar.                                                                                  |
| `properties:ARCHIVO:clave`  | Propiedad Java, incluidos escapes y continuaciones.                                                  |
| `regex:ARCHIVO:PATRÓN`      | Primer grupo capturado en un archivo de texto UTF-8.                                                 |

El extractor JSON admite comentarios y comas finales en archivos `devcontainer.json`, conservando las líneas originales de evidencia.

Los archivos de los extractores son relativos al directorio del manifiesto detectado; las rutas absolutas, `..` y enlaces simbólicos se rechazan. Los manifiestos se limitan a 2 MiB. Las propiedades `${...}` del mismo POM se resuelven cuando es posible; las heredadas o cíclicas se indican como no resueltas. No se cargan reglas desde el proyecto analizado ni se ejecutan scripts. Se omiten `target`, `build`, `out`, directorios habituales de dependencias y las salidas `kind="output"` de `.classpath`. Los manifiestos idénticos se muestran una vez; `-v` indica las copias identificadas.

La regla Maven prioriza la configuración del plugin compilador, incluso en `pluginManagement`, sobre las propiedades del POM. Advierte si `source` y `target` difieren. `[compat.java]` relaciona el nivel declarado con el rango de JDK derivado, por ejemplo `1.6 = 8..11`; no verifica lo instalado. El wrapper, el valor predeterminado del devcontainer y `maven.version` se muestran por separado. `build.args.MAVEN_VERSION` prevalece sobre `ARG MAVEN_VERSION` del Dockerfile; una propiedad `maven.version` no implica que sea la versión instalada o la del wrapper. No se resuelven POM heredados.

Por ejemplo, una regla de usuario puede cambiar la prioridad Java sin recompilar. Al reemplazar la regla completa, incluye también los demás extractores y rangos que quieras conservar:

```ini
[rule]
id=java-maven
name=Java / Maven
detect=pom.xml
[extract]
java.declared=xml:pom.xml:/project/properties/java.version | xml:pom.xml:/project/properties/maven.compiler.release
[compat.java]
1.6=8..11
17=17..
```

En JSON, `version` vale `1`, `detections` contiene las detecciones y sus `values` tipados con `value`, `evidence`, `line` y `selector`; `jdk_range` aparece cuando hay una entrada de compatibilidad. `projects` agrupa índices de `detections` por `root`, y `warnings` recoge errores y discrepancias. Con `-v` se incluyen las copias idénticas. `pinfo -l --json` devuelve `rules` con su archivo y origen. Una versión declarada o predeterminada no representa necesariamente la versión efectiva o instalada: `verification: "not_implemented"` indica que no se han comprobado herramientas. Se devuelve `0` tras el análisis, `1` si no puede abrirse el directorio o no existe la regla solicitada y `2` ante argumentos inválidos.

## todo

`todo` escanea el directorio actual y muestra progresivamente las palabras clave `TODO:`, `FIX:`, `ERROR:` y `BUG:`, con tipo, archivo, línea y texto. Los dos puntos y al menos un espacio literal después son obligatorios. En archivos JavaScript y TypeScript intenta limitar las coincidencias a comentarios, pero usa un análisis ligero, no un parser completo: las plantillas con interpolaciones pueden generar falsos positivos y las expresiones dentro de ellas no se inspeccionan de forma fiable. En los demás archivos busca las palabras clave en cualquier parte de la línea, incluso en cadenas o código. `todo -l` consulta la última instantánea sin escanear; `todo -rm N` elimina una entrada guardada, sin modificar el archivo original. Un nuevo escaneo puede volver a encontrarla.

En una terminal interactiva, cuando hay más de 20 resultados, el menú permite navegar con `<`, `>`, un número de página o `q`. Se omiten enlaces simbólicos, archivos binarios o mayores de 1 MiB y directorios habituales de dependencias y compilación. El escaneo se limita a 10.000 resultados y 64 niveles de profundidad; los errores de lectura se muestran como advertencias.

Las instantáneas son independientes por directorio y se guardan en `$XDG_STATE_HOME/nieves-terminal/todo`, o en `~/.local/state/nieves-terminal/todo`.

`todo --json` escanea y guarda la instantánea, y escribe en stdout un objeto con `items` (`type`, `path`, `task`), `errors`, `truncated`, `skipped_files`, `skipped_directories` y `shortened_tasks`. `truncated` indica que se alcanzó el límite de resultados. Los archivos grandes, la profundidad y las tareas recortadas se cuentan por separado; los binarios, enlaces y directorios excluidos deliberadamente no se cuentan. Tanto el escaneo normal como el JSON devuelven `3` si se alcanzó un límite, hubo recortes o hubo errores de lectura; `0` indica un escaneo completo dentro de las exclusiones descritas. Los errores de persistencia devuelven `1` y los argumentos inválidos `2`.

```json
{
  "version": 1,
  "errors": 0,
  "truncated": false,
  "skipped_files": 0,
  "skipped_directories": 0,
  "shortened_tasks": 0,
  "items": [{ "type": "TODO", "path": "main.c:1", "task": "TODO: example" }]
}
```

## ts

`ts [MILISEGUNDOS]` muestra un timestamp Unix en milisegundos, su fecha local y una distancia aproximada respecto al presente. Sin argumento usa la hora actual. Acepta valores negativos, por ejemplo `ts -1`.

## wallpaper

`wallpaper RUTA` aplica una imagen compartida por toda la ventana y copia el archivo a `$XDG_CONFIG_HOME/nieves-terminal/wallpapers/` (o `~/.config/nieves-terminal/wallpapers/`). Con un perfil seleccionado se guarda en él; sin perfil permanece durante la sesión y se muestra un aviso. Las pestañas, notas y respuestas pueden mostrar la imagen según sus opacidades.

`wallpaper` muestra la configuración; `wallpaper -m fill|fit|center|tile` cambia el ajuste, `wallpaper -d N` establece el oscurecimiento y `wallpaper --opacity N` la opacidad de la imagen, ambos entre 0 y 100. `wallpaper -a focus|always|never` cambia la política de animación y `wallpaper -b true|false` activa o desactiva su pausa con batería. `wallpaper -rm` o `--remove` quita el fondo sin borrar la copia. Estas opciones también se guardan en el perfil activo. Preferencias permite seleccionar la imagen y ajustar y previsualizar estos valores.

Requiere una ventana de Nieves y una imagen legible de hasta 32 MiB y 64 millones de píxeles. Los GIF animados se reproducen hasta a 30 fps con una instancia por ventana; el perfil permite elegir `wallpaper_animate=focus|always|never` y `wallpaper_pause_on_battery=true|false`. El soporte de otros formatos animados depende del decodificador GdkPixbuf instalado. Los vídeos aún no están implementados. La opacidad de las pestañas y el oscurecimiento afectan a sus fondos, no al texto.

## killport

`killport PUERTO` busca sockets TCP en escucha y sockets UDP locales para el número de puerto indicado. Si identifica un único proceso dueño, muestra su PID y nombre y pide confirmación; `s` o `y` envía `SIGTERM`, y cualquier otra respuesta cancela. Requiere una terminal interactiva y no usa `SIGKILL`.

No envía señales si hay varios dueños visibles, si algún socket no se puede asociar a un proceso, o si el dueño cambia durante la confirmación. La visibilidad depende de `/proc`, los permisos y el espacio de nombres de red; un descriptor compartido con un proceso inaccesible puede no ser detectable. Protege PID 1 y la propia shell, y requiere soporte de `pidfd` y permisos para enviar la señal. `SIGTERM` puede ser ignorada y no garantiza que el puerto quede libre.

## profile

Gestiona la selección de perfiles visuales desde la shell:

| Comando              | Descripción                                                                          |
| -------------------- | ------------------------------------------------------------------------------------ |
| `profile -l`         | Lista `default`, los perfiles guardados y `config` cuando está disponible.           |
| `profile -c NOMBRE`  | Crea y selecciona un perfil con la configuración actual, sin sobrescribir otro.      |
| `profile -e NOMBRE`  | Edita un perfil guardado con `$VISUAL`, `$EDITOR` o `vi`.                            |
| `profile -rm NOMBRE` | Elimina un perfil guardado que no esté seleccionado.                                 |
| `profile default`    | Desactiva el perfil actual y selecciona `default`.                                   |
| `profile NOMBRE`     | Aplica el perfil a la ventana y shell actuales y lo recuerda para próximas ventanas. |
| `profile -p NOMBRE`  | Forma compatible de `profile NOMBRE`.                                                |

`NOMBRE` puede ser un perfil guardado, `default` o `config` si existe la configuración de usuario. `-c` conserva también el fondo temporal y sus ajustes; `-e` requiere un perfil guardado y recarga los cambios si está seleccionado. `default` y `config` no se pueden editar con `-e` ni eliminar. Para eliminar el perfil seleccionado, primero usa `profile default`; la selección se guarda en `$XDG_CONFIG_HOME/nieves-terminal/selected-profile` o `~/.config/nieves-terminal/selected-profile`, y los perfiles en el subdirectorio `profiles/`.

Al mover una terminal a otra ventana, su apariencia adopta el perfil de destino; los colores que la shell ya cargó para el prompt y los comandos permanecen hasta iniciar una shell nueva.

Para perfiles cuyo nombre comienza con `-`, usa `profile -p NOMBRE`, ya que esos argumentos pueden tener significado especial.

## icat

```text
icat [-w ANCHO | --width ANCHO] [-H ALTO | --height ALTO] [--] RUTA
```

`ANCHO` y `ALTO` son enteros positivos en píxeles. Con solo uno de ellos se conserva la proporción; con ambos se usa el tamaño indicado, ajustándolo al espacio de la terminal si es necesario. Sin opciones, se mantiene el ajuste predeterminado. Las opciones pueden ir antes o después de la ruta; usa `--` antes de una ruta que empiece por `-`.

`icat -h` o `icat --help` muestra la ayuda.

Muestra la imagen de `RUTA` en una terminal interactiva. Acepta rutas relativas o absolutas y `~`; usa comillas si contienen espacios. Fuera de la ventana de Nieves utiliza una representación compatible con terminales de texto: las dimensiones se refieren a los píxeles de esa representación, no necesariamente a los píxeles físicos de pantalla. No admite redirigir la salida a un archivo o tubería.

## mon

```text
mon [cpu | gpu | mm | proc | port | net | disk | temp | -t [N] | --top [N] | -1 | --once | --json | --keys | -h | --help]
```

| Comando                 | Descripción                                                                                       |
| ----------------------- | ------------------------------------------------------------------------------------------------- |
| `mon`                   | Abre el resumen de CPU, memoria, GPU y sistema.                                                   |
| `mon cpu`               | Muestra información de CPU y sus hilos lógicos.                                                   |
| `mon gpu`               | Muestra las GPU detectadas.                                                                       |
| `mon mm`                | Muestra memoria RAM, swap y VRAM AMD.                                                             |
| `mon proc`              | Abre la vista de procesos completa, sin límite de diez filas.                                     |
| `mon port`              | Muestra tráfico TCP aproximado por puerto y puertos en escucha con sus procesos accesibles.       |
| `mon net`               | Muestra interfaces, tasas de tráfico, velocidad de enlace, errores y conexiones TCP establecidas. |
| `mon disk`              | Muestra E/S, latencia media y uso de sistemas de archivos e inodos.                               |
| `mon temp`              | Muestra sensores térmicos, ventiladores y baterías disponibles.                                   |
| `mon -t [N]`            | Muestra los procesos con más uso de CPU.                                                          |
| `mon --top [N]`         | Equivalente a `mon -t [N]`.                                                                       |
| `mon -1`                | Muestra una sola muestra sin secuencias de terminal.                                              |
| `mon --json`            | Muestra una muestra de CPU, memoria y GPU en JSON.                                                |
| `mon -h` o `mon --help` | Muestra la ayuda breve y las teclas principales.                                                  |
| `mon --keys`            | Muestra los controles de navegación y acciones sobre procesos.                                    |

`N` es el número máximo de procesos y debe ser un entero positivo; si se omite, se usan 10. En una terminal interactiva, `mon` se actualiza continuamente y se cierra con `q` o `Ctrl+C`; con salida redirigida muestra una sola muestra. Los parámetros anteriores no se combinan. Consulta [Características](features.md#monitor-del-sistema) para los controles y las métricas.

`mon --json` toma dos lecturas de CPU separadas por unos 200 ms. Incluye `cpu_percent`, memoria en bytes y una lista `gpus` con las métricas disponibles; `null` representa datos desconocidos y una lista vacía indica que no se detectaron GPU. Todavía no incluye procesos, red, discos ni sensores generales. Si no puede acceder al directorio de GPU, `gpus` es `null`.

Cada GPU incluye `name`, `driver`, `busy_percent`, `vram_used_bytes`, `vram_total_bytes`, `frequency_mhz`, `max_frequency_mhz`, `temperature_celsius` y `power_watts`; los valores desconocidos son `null`.

```json
{
  "version": 1,
  "cpu_percent": 12.5,
  "memory": {
    "total_bytes": 2048,
    "available_bytes": 1024,
    "swap_total_bytes": 0,
    "swap_free_bytes": 0,
    "cached_bytes": 256,
    "buffers_bytes": 128
  },
  "gpus": []
}
```

En las cuatro vistas nuevas, `↑`/`↓` desplazan, espacio pausa, `+`/`-` cambia el intervalo y `q` o `Esc` sale. Con salida redirigida se toma una muestra sin secuencias de terminal; las tasas se calculan entre dos lecturas.

`mon port` muestra `?` cuando no puede asociar un socket a un proceso. La tabla de tráfico suma, por número de puerto local, las tasas de los sockets TCP establecidos presentes en ambas muestras, IPv4 e IPv6 incluidos. RX son bytes recibidos y TX CONF son bytes de aplicación confirmados por el receptor; no son bytes de interfaz ni incluyen cabeceras o retransmisiones. Son cifras aproximadas: excluyen conexiones nuevas o cerradas entre muestras y tráfico en otros estados TCP. `-` indica que no hay una pareja de muestras comparable; UDP no dispone de estos contadores. La lectura usa `sock_diag` sin requerir root, pero puede no estar disponible según el kernel, los permisos o el espacio de nombres de red. Las tasas de `mon net` son por interfaz. `mon disk` calcula la latencia media a partir de los contadores de operaciones y solo consulta uso de montajes locales reconocidos; no consulta montajes de red ni FUSE. Los sensores y la velocidad de enlace dependen del hardware y de los permisos.

Los textos de las vistas nuevas y las ayudas admiten archivos INI con una sección `[mon]`; las claves ausentes usan inglés. Para usar el ejemplo [es.ini](../modules/mon/lang/es.ini), inicia Nieves desde otra shell con `NIEVES_MON_LANGUAGE_FILE` apuntando a ese archivo. Esto no traduce todavía todos los textos anteriores de `mon`.

```sh
NIEVES_MON_LANGUAGE_FILE="$PWD/modules/mon/lang/es.ini" ./build/nieves-terminal
```

## fnote

Notas asociadas al repositorio Git actual o, fuera de uno, al directorio de trabajo.

```text
fnote | fnote -c NOMBRE | fnote -e NOMBRE|N | fnote -i NOMBRE|N
fnote -l | fnote -f TEXTO | fnote -rm NOMBRE|N [-y]
fnote --run COMANDO [-c NOMBRE] [--open] [--append | --force] [-q]
COMANDO 2>&1 | fnote [-c NOMBRE] [--open] [--append | --force]
```

| Comando                     | Descripción                                                     |
| --------------------------- | --------------------------------------------------------------- |
| `fnote`                     | Abre una nota nueva; con stdin redirigido captura su contenido. |
| `fnote -c NOMBRE`           | Crea y abre una nota con nombre.                                |
| `fnote -e NOMBRE\|N`        | Abre una nota existente.                                        |
| `fnote -i NOMBRE\|N`        | Muestra el contenido de una nota.                               |
| `fnote -l`                  | Lista las notas del proyecto.                                   |
| `fnote -f TEXTO`            | Busca texto literal; también se admite `--find`.                |
| `fnote -rm NOMBRE\|N [-y]`  | Elimina una nota tras confirmar; `-y` omite la confirmación.    |
| `fnote -h` o `fnote --help` | Muestra la ayuda.                                               |

Los archivos se guardan en `<Escritorio>/fnote/<proyecto>/<nombre>-<milisegundos Unix>.md`, o bajo `fnote_dir/<proyecto>/` si se configura esa ruta absoluta. El proyecto es el nombre de la raíz del repositorio Git que contiene el directorio actual; fuera de Git es el nombre del propio directorio. Un encabezado conserva la ruta completa y separa los proyectos que comparten nombre. Las notas guardadas en las carpetas antiguas `<proyecto>-fnote` aparecen en el listado y permanecen en su ubicación original, sin migración automática.

Los espacios del nombre se convierten en guiones y se eliminan barras y caracteres de control. Una nota gráfica sin nombre se guarda como `nota-<milisegundos>.md`. Crear otra nota con el mismo nombre genera una versión nueva e informa cuántas hay. `fnote -l` muestra nombre, fecha legible y número, agrupando las versiones de cada nombre con la más reciente primero. Los números corresponden al listado actual; los nombres numéricos se interpretan como números de lista. Al seleccionar por nombre se usa la versión más reciente. Si hay varias, `-rm NOMBRE` confirma el borrado de la más reciente; `-y` omite esa confirmación. La búsqueda distingue mayúsculas y muestra `N:LÍNEA: fragmento`.

Para capturar un comando nuevo o la salida de una tubería:

```sh
fnote -c "notas rapidas"
fnote --run "make test" -c temporal --open
make test 2>&1 | fnote -c temporal --append
fnote --run "make test" -c temporal --force -q
```

Sin `-c`, las capturas usan `run-<comando>-<milisegundos>.md` o `stdin-<milisegundos>.md`. Una captura con nombre repetido crea otra versión; `--append` añade una sección a la versión más reciente y `--force` la reemplaza. Si no existe ninguna, ambas crean una nota. Estas opciones requieren un nombre y son incompatibles entre sí.

`--run` utiliza el despachador de Nieves, incluidos sus alias y `~/.bashrc_nt` cuando está disponible. Conserva stdin, muestra stdout y stderr en sus respectivos canales y guarda el texto sin ANSI ni OSC, resolviendo retornos de carro y reemplazando UTF-8 inválido. `-q` o `--quiet` suprime la salida mostrada, solo con `--run`. El resultado es el código del comando; SIGINT se registra como interrupción y devuelve 130. Si falla el guardado o la apertura solicitada después de un comando exitoso, devuelve error. Una captura desde stdin indica su origen y no conoce el código ni la duración del productor.

Las notas se guardan con permisos privados (`0600`) y se actualizan atómicamente aproximadamente cada segundo. Cada captura se limita a 10 MB; al superar ese tamaño se conservan hasta las primeras y últimas 2000 líneas, con un aviso de las omitidas. Líneas individuales muy largas también pueden recortarse. Las notas acumuladas tienen un límite técnico cercano a 2 GB. La salida puede contener datos sensibles y los programas pueden cambiar su formato al no escribir en una TTY.

`--open` abre la captura en Nieves durante su ejecución: la pestaña es de solo lectura y pasa a editable al terminar. Si la captura supera los límites seguros del editor, la actualización de la vista se detiene y el contenido permanece en el archivo. Fuera de Nieves muestra la ruta al terminar y usa `$EDITOR` si está definido. `fnote_run_open=true` en `nieves.conf` activa esta apertura por defecto. `fnote --run` no recupera la salida de comandos anteriores.

## req

Envía peticiones HTTP y trabaja con archivos REST.

```text
req [--json] MÉTODO URL [-H CABECERA] [-d CUERPO]
req -r ARCHIVO [--list | --all | --request NOMBRE]
req -e [ARCHIVO]
req -l [-n N | ID [-s] | --clear]
req -h | --help
```

`-H` o `--header` añade cabeceras y `-d` o `--data` un cuerpo. `-r` o `--file` lista las peticiones de un archivo; `--all` las ejecuta en orden y `--request` ejecuta solo la nombrada, sin sus dependencias. `-e` o `--edit` abre el editor REST. `-l`, `--list` o `--history` consulta el historial; `ID -s` o `ID --send` reenvía una entrada y `--clear` lo borra, ambos con confirmación.

```sh
req GET https://api.example.com/users
req POST https://api.example.com/users -H 'Content-Type: application/json' -d '{"name":"Ana"}'
req -r api.rest --all
req -e api.rest
```

La respuesta se limita a 2 MB. La CLI y los archivos de respuesta guardados pueden revelar secretos; el filtrado del panel y del historial no es completo. Evita credenciales literales y revisa las salidas antes de compartirlas. Consulta la [referencia de req](req-reference.md) para el formato REST, historial, editor y detalles de seguridad.

Para peticiones directas, `--json` devuelve `status`, `truncated`, `bytes` (bytes retenidos), `body` y `body_encoding`. El cuerpo es texto UTF-8 cuando es válido y no contiene NUL; en otro caso está codificado en Base64. Los caracteres de control se representan mediante escapes JSON. Un fallo al guardar el historial aparece en `history_error` sin cambiar el código de la petición. Las respuestas HTTP erróneas o truncadas conservan el cuerpo y los metadatos junto a `error` y `code`; los fallos de transporte no tienen respuesta. `--json` no se combina con los modos de archivos, editor o historial.

```json
{
  "version": 1,
  "status": 200,
  "truncated": false,
  "bytes": 11,
  "body_encoding": "utf-8",
  "body": "{\"ok\":true}"
}
```

El código de salida es `0` para respuestas HTTP inferiores a 400 completas, `1` para errores HTTP o de transporte, `2` para argumentos inválidos y `3` para cualquier respuesta truncada, incluso si su estado HTTP es de error. Por compatibilidad, `--metadata-json` sigue escribiendo metadatos versionados en stderr y el cuerpo de texto en stdout; sus errores pueden ser texto y las respuestas binarias no se escriben como cuerpo. No se combina con `--json`.

## Opciones de inicio

Estas opciones se pasan al iniciar `./build/nieves-terminal` o `./build/nieves-shell`; no son subcomandos de `profile`:

| Opción                                         | Descripción                                                                     |
| ---------------------------------------------- | ------------------------------------------------------------------------------- |
| `--profile NOMBRE`, `--p NOMBRE` o `-p NOMBRE` | Inicia la instancia con el perfil indicado, sin cambiar la selección recordada. |
| `--save-profile NOMBRE` o `--sp NOMBRE`        | Guarda el tema actual como perfil nuevo y termina.                              |
| `--list-profiles` o `--lp`                     | Lista los perfiles guardados y termina.                                         |
| `--delete-profile NOMBRE` o `--dp NOMBRE`      | Elimina un perfil guardado no seleccionado y termina, sin pedir confirmación.   |

Los nombres de perfiles admiten letras ASCII, números, guiones y guiones bajos; `default` y `config` son nombres reservados. Guardar no sobrescribe un perfil existente.

La aplicación gráfica usa una instancia por sesión D-Bus: iniciar `nt` de nuevo abre otra ventana en el proceso existente. `nt --tab DIR` abre una pestaña en la última ventana activa, o crea una ventana si aún no existe. `nt --new-instance` inicia un proceso independiente; un perfil indicado explícitamente con `--profile` también usa un proceso independiente. Estas opciones no están disponibles en `nieves-shell`.

Las pestañas pueden trasladarse entre ventanas del mismo proceso, pero no entre instancias independientes. El traslado no inicia otra shell ni detiene la existente; una ventana de origen que queda vacía se cierra automáticamente.

La shell de consola también admite `--help` o `-h` para mostrar su ayuda y `--version` para mostrar la versión:

```sh
./build/nieves-terminal --profile trabajo
./build/nieves-shell --help
```

Para invocar `req` directamente desde otra shell, sin iniciar una sesión interactiva de Nieves, utiliza `./build/nieves-shell --req` seguido de los argumentos de `req`, por ejemplo `./build/nieves-shell --req GET https://api.example.com/users`.
