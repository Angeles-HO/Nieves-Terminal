# Comandos

Esta guía recoge los comandos propios de la shell de Nieves Terminal. Los demás comandos, como `ls` o `git`, se ejecutan mediante `/bin/sh` o, si está configurado, Bash con `~/.bashrc_nt`; sus opciones dependen de cada programa.

## Propuestas para implementar

### Monitoreo

- [`mon port`](#mon) - puertos, proceso dueño y tráfico TCP aproximado por puerto; contadores UDP no disponibles [x]
- [`mon net`](#mon) - interfaces, ancho de banda, conexiones TCP establecidas y errores [x]
- [`mon disk`](#mon) - I/O por disco, uso, inodos y latencia [x]
- [`mon temp`](#mon) - sensores, temperatura, batería y ventiladores [x]

### Seguridad y protección

- [`killport`](#killport) - envía SIGTERM al dueño identificable de un puerto, con confirmación [x]

### Comandos existentes

- [`alias -e`](#alias) - edita el comando de un alias en `$EDITOR` [x]

## Comandos básicos

| Comando                  | Descripción                                            |
| ------------------------ | ------------------------------------------------------ |
| `help`                   | Muestra la ayuda y los módulos disponibles.            |
| `exit`                   | Cierra la sesión de la shell.                          |
| `reload` o `nt --reload` | Reinicia la ventana de Nieves en el directorio actual. |

`cd` admite rutas relativas o absolutas y `~`; usa comillas para rutas con espacios. Al cerrar, la shell devuelve el estado del último comando ejecutado; si no se ejecutó ninguno, devuelve `0`. Las líneas vacías y `exit` no cambian ese estado.

Después de compilar, `reload` o `nt --reload` inicia los ejecutables actualizados y cierra la ventana anterior. Solo funciona dentro de Nieves y requiere que la ventana tenga una sola pestaña y ningún proceso activo, para evitar perder otras sesiones o trabajos. Si el arranque falla, la ventana actual permanece abierta. El contenido y el historial visible de la terminal no se conservan; el historial guardado de comandos sí.

## z

La shell registra los cambios de directorio interactivos exitosos hechos con `cd ruta` y los saltos exitosos con `z`, junto con la fecha. `z` o `z -l` lista el historial ordenado por frecuencia, indicando por separado el número de entrada y las visitas. `z 1h` o `z -l 1h` filtra la última hora; también admite minutos (`m`), días (`d`) o semanas (`w`), aunque solo se conservan las últimas 24 horas.

`z 1` o `z -o 1` cambia al primer directorio de la última lista mostrada, incluso si era una lista filtrada, siempre que tenga alguna visita vigente. Antes de mostrar una lista, el número se aplica al historial completo. `z texto` cambia al directorio existente más frecuente que coincida de forma difusa; usa `z -- 123` para buscar texto numérico o `z -- -texto` para texto que empiece por `-`. El salto todavía usa frecuencia, no una puntuación de frecency. Consulta `z -h` o `z --help` para ver la ayuda. `z` cambia el directorio por sí mismo: no se escribe `cd z -o 1`.

Las visitas se guardan en `$XDG_STATE_HOME/nieves-terminal/directories`, o en `~/.local/state/nieves-terminal/directories`, con permisos `0600`. Al ejecutar `z` se eliminan del archivo las visitas con más de 24 horas; no hay limpieza en segundo plano ni un límite de cantidad. El registro contiene rutas y fechas y puede eliminarse si no se desea conservarlo. No registra `cd` sin argumento ni `cd` no interactivos; los saltos exitosos con `z` sí se registran también en modo no interactivo.

## preview

`preview ARCHIVO` muestra una imagen o la primera página de un PDF. Para PDF requiere `pdftoppm` de Poppler; la página se convierte en un directorio temporal privado y se muestra mediante `icat`. Usa `preview -- ARCHIVO` para rutas que comienzan con `-`. Fuera de una terminal interactiva no se muestra la imagen.

## alias

Administra alias propios de Nieves. `COMANDO` es el texto que se ejecutará al invocar el alias; `DESCRIPCIÓN` es opcional al crearlo.

| Comando                                 | Descripción                              |
| --------------------------------------- | ---------------------------------------- |
| `alias -c NOMBRE COMANDO [DESCRIPCIÓN]` | Crea o sobrescribe un alias.             |
| `alias -e NOMBRE`                       | Edita el comando con `$EDITOR`.          |
| `alias -ev NOMBRE COMANDO`              | Cambia el comando de un alias existente. |
| `alias -ed NOMBRE DESCRIPCIÓN`          | Cambia su descripción.                   |
| `alias -rm NOMBRE`                      | Elimina el alias.                        |
| `alias -l`                              | Lista los alias de Nieves.               |
| `alias -i NOMBRE`                       | Muestra los datos de un alias.           |

Los nombres admiten hasta 64 letras ASCII, números, guiones y guiones bajos; los nombres de comandos internos están reservados. Los alias aceptan argumentos adicionales y pueden encadenarse, pero no formar ciclos. Entrecomilla comandos y descripciones con espacios:

```sh
alias -c ll "ls -la" "Listar archivos"
ll /tmp
alias -i ll
```

Los alias de Nieves son independientes de los de Bash y se guardan en la configuración del usuario. Hay más detalles en [Características](features.md#alias-de-nieves).

`alias -e NOMBRE` abre el comando actual en `$EDITOR` (o `vi` si no está definido). Guarda una sola línea no vacía; la descripción se conserva. Si el editor falla o el comando cambia mientras se edita, la edición no se guarda.

## todo

`todo` escanea el directorio actual y muestra progresivamente las palabras clave `TODO:`, `FIX:`, `ERROR:` y `BUG:`, con tipo, archivo, línea y texto. Los dos puntos y al menos un espacio literal después son obligatorios; por ahora se buscan las palabras clave sin interpretar comentarios de cada lenguaje. `todo -l` consulta la última instantánea sin escanear; `todo -d N` elimina una entrada guardada, sin modificar el archivo original. Un nuevo escaneo puede volver a encontrarla.

En una terminal interactiva, cuando hay más de 20 resultados, el menú permite navegar con `<`, `>`, un número de página o `q`. Se omiten enlaces simbólicos, archivos binarios o mayores de 1 MiB y directorios habituales de dependencias y compilación. El escaneo se limita a 10.000 resultados y 64 niveles de profundidad; los errores de lectura se muestran como advertencias.

Las instantáneas son independientes por directorio y se guardan en `$XDG_STATE_HOME/nieves-terminal/todo`, o en `~/.local/state/nieves-terminal/todo`.

## ts

`ts [MILISEGUNDOS]` muestra un timestamp Unix en milisegundos, su fecha local y una distancia aproximada respecto al presente. Sin argumento usa la hora actual. Acepta valores negativos, por ejemplo `ts -1`.

## wallpaper

`wallpaper RUTA` aplica una imagen compartida por toda la ventana y copia el archivo a `$XDG_CONFIG_HOME/nieves-terminal/wallpapers/` (o `~/.config/nieves-terminal/wallpapers/`). Con un perfil seleccionado se guarda en él; sin perfil permanece durante la sesión y se muestra un aviso. Las pestañas, notas y respuestas pueden mostrar la imagen según sus opacidades.

`wallpaper` muestra la configuración; `wallpaper -m fill|fit|center|tile` cambia el ajuste (también `-fill`, `-fit`, `-center` y `-tile`), `wallpaper -d N` establece el oscurecimiento y `wallpaper -o N` la opacidad de la imagen, ambos entre 0 y 100. `wallpaper -a focus|always|never` cambia la política de animación y `wallpaper -b true|false` activa o desactiva su pausa con batería. `wallpaper -rm` (también `--clear` o `-c`) quita el fondo sin borrar la copia. Estas opciones también se guardan en el perfil activo. Preferencias permite seleccionar la imagen y ajustar y previsualizar estos valores.

Requiere una ventana de Nieves y una imagen legible de hasta 32 MiB y 64 millones de píxeles. Los GIF animados se reproducen hasta a 30 fps con una instancia por ventana; el perfil permite elegir `wallpaper_animate=focus|always|never` y `wallpaper_pause_on_battery=true|false`. El soporte de otros formatos animados depende del decodificador GdkPixbuf instalado. Los vídeos aún no están implementados. La opacidad de las pestañas y el oscurecimiento afectan a sus fondos, no al texto.

## killport

`killport PUERTO` busca sockets TCP en escucha y sockets UDP locales para el número de puerto indicado. Si identifica un único proceso dueño, muestra su PID y nombre y pide confirmación; `s` o `y` envía `SIGTERM`, y cualquier otra respuesta cancela. Requiere una terminal interactiva y no usa `SIGKILL`.

No envía señales si hay varios dueños visibles, si algún socket no se puede asociar a un proceso, o si el dueño cambia durante la confirmación. La visibilidad depende de `/proc`, los permisos y el espacio de nombres de red; un descriptor compartido con un proceso inaccesible puede no ser detectable. Protege PID 1 y la propia shell, y requiere soporte de `pidfd` y permisos para enviar la señal. `SIGTERM` puede ser ignorada y no garantiza que el puerto quede libre.

## profile

Gestiona la selección de perfiles visuales desde la shell:

| Comando             | Descripción                                                                          |
| ------------------- | ------------------------------------------------------------------------------------ |
| `profile -l`        | Lista `default`, los perfiles guardados y `config` cuando está disponible.           |
| `profile -c NOMBRE` | Crea y selecciona un perfil con la configuración actual, sin sobrescribir otro.      |
| `profile -e NOMBRE` | Edita un perfil guardado con `$VISUAL`, `$EDITOR` o `vi`.                            |
| `profile NOMBRE`    | Aplica el perfil a la ventana y shell actuales y lo recuerda para próximas ventanas. |
| `profile -p NOMBRE` | Forma compatible de `profile NOMBRE`.                                                |

`NOMBRE` puede ser un perfil guardado, `default` o `config` si existe la configuración de usuario. `-c` conserva también el fondo temporal y sus ajustes; `-e` requiere un perfil guardado y recarga los cambios si está seleccionado. `default` y `config` no se pueden editar con `-e`. Para eliminar perfiles, consulta las opciones de inicio más abajo.

Para perfiles llamados `-l`, `-p`, `-c` o `-e`, usa `profile -p NOMBRE`, ya que esos argumentos tienen significado especial.

## icat

```text
icat [-w ANCHO | --width ANCHO] [-h ALTO | --height ALTO] [--] RUTA
```

`ANCHO` y `ALTO` son enteros positivos en píxeles. Con solo uno de ellos se conserva la proporción; con ambos se usa el tamaño indicado, ajustándolo al espacio de la terminal si es necesario. Sin opciones, se mantiene el ajuste predeterminado. Las opciones pueden ir antes o después de la ruta; usa `--` antes de una ruta que empiece por `-`.

Muestra la imagen de `RUTA` en una terminal interactiva. Acepta rutas relativas o absolutas y `~`; usa comillas si contienen espacios. Fuera de la ventana de Nieves utiliza una representación compatible con terminales de texto: las dimensiones se refieren a los píxeles de esa representación, no necesariamente a los píxeles físicos de pantalla. No admite redirigir la salida a un archivo o tubería.

## mon

```text
mon [cpu | gpu | mm | proc | port | net | disk | temp | -t [N] | --top [N] | -1 | -h [-n] | --help [-n]]
```

| Comando                       | Descripción                                                                                       |
| ----------------------------- | ------------------------------------------------------------------------------------------------- |
| `mon`                         | Abre el resumen de CPU, memoria, GPU y sistema.                                                   |
| `mon cpu`                     | Muestra información de CPU y sus hilos lógicos.                                                   |
| `mon gpu`                     | Muestra las GPU detectadas.                                                                       |
| `mon mm`                      | Muestra memoria RAM, swap y VRAM AMD.                                                             |
| `mon proc`                    | Abre la vista de procesos completa, sin límite de diez filas.                                     |
| `mon port`                    | Muestra tráfico TCP aproximado por puerto y puertos en escucha con sus procesos accesibles.       |
| `mon net`                     | Muestra interfaces, tasas de tráfico, velocidad de enlace, errores y conexiones TCP establecidas. |
| `mon disk`                    | Muestra E/S, latencia media y uso de sistemas de archivos e inodos.                               |
| `mon temp`                    | Muestra sensores térmicos, ventiladores y baterías disponibles.                                   |
| `mon -t [N]`                  | Muestra los procesos con más uso de CPU.                                                          |
| `mon --top [N]`               | Equivalente a `mon -t [N]`.                                                                       |
| `mon -1`                      | Muestra una sola muestra sin secuencias de terminal.                                              |
| `mon -h` o `mon --help`       | Muestra la ayuda breve y las teclas principales.                                                  |
| `mon -h -n` o `mon --help -n` | Muestra los controles de navegación y acciones sobre procesos.                                    |

`N` es el número máximo de procesos y debe ser un entero positivo; si se omite, se usan 10. En una terminal interactiva, `mon` se actualiza continuamente y se cierra con `q` o `Ctrl+C`; con salida redirigida muestra una sola muestra. Los parámetros anteriores no se combinan. Consulta [Características](features.md#monitor-del-sistema) para los controles y las métricas.

En las cuatro vistas nuevas, `↑`/`↓` desplazan, espacio pausa, `+`/`-` cambia el intervalo y `q` o `Esc` sale. Con salida redirigida se toma una muestra sin secuencias de terminal; las tasas se calculan entre dos lecturas.

`mon port` muestra `?` cuando no puede asociar un socket a un proceso. La tabla de tráfico suma, por número de puerto local, las tasas de los sockets TCP establecidos presentes en ambas muestras, IPv4 e IPv6 incluidos. RX son bytes recibidos y TX CONF son bytes de aplicación confirmados por el receptor; no son bytes de interfaz ni incluyen cabeceras o retransmisiones. Son cifras aproximadas: excluyen conexiones nuevas o cerradas entre muestras y tráfico en otros estados TCP. `-` indica que no hay una pareja de muestras comparable; UDP no dispone de estos contadores. La lectura usa `sock_diag` sin requerir root, pero puede no estar disponible según el kernel, los permisos o el espacio de nombres de red. Las tasas de `mon net` son por interfaz. `mon disk` calcula la latencia media a partir de los contadores de operaciones y solo consulta uso de montajes locales reconocidos; no consulta montajes de red ni FUSE. Los sensores y la velocidad de enlace dependen del hardware y de los permisos.

Los textos de las vistas nuevas y las ayudas admiten archivos INI con una sección `[mon]`; las claves ausentes usan inglés. Para usar el ejemplo [es.ini](../modules/mon/lang/es.ini), inicia Nieves desde otra shell con `NIEVES_MON_LANGUAGE_FILE` apuntando a ese archivo. Esto no traduce todavía todos los textos anteriores de `mon`.

```sh
NIEVES_MON_LANGUAGE_FILE="$PWD/modules/mon/lang/es.ini" ./build/nieves-terminal
```

## fnote

Notas asociadas al directorio de trabajo actual.

```text
fnote [-l | -o N | -f TEXTO | --find TEXTO | [-c NOMBRE] [-e COMANDO] [--open] | -h]
```

| Comando                                 | Descripción                                                       |
| --------------------------------------- | ----------------------------------------------------------------- |
| `fnote`                                 | Abre una nota nueva para el proyecto actual.                      |
| `fnote -l`                              | Lista las notas guardadas del proyecto con sus números y rutas.   |
| `fnote -o N`                            | Abre la nota guardada identificada por el número `N` de la lista. |
| `fnote -f TEXTO` o `fnote --find TEXTO` | Busca texto literal en las notas guardadas del proyecto.          |
| `fnote -c NOMBRE`                       | Crea una nota vacía con ese nombre.                               |
| `fnote -e COMANDO`                      | Ejecuta el comando, muestra su salida y la guarda en una nota.    |
| `fnote -c NOMBRE -e COMANDO`            | Captura la salida en una nota con nombre.                         |
| `fnote -h`                              | Muestra la ayuda.                                                 |

La búsqueda distingue mayúsculas y minúsculas y muestra `N:LÍNEA: fragmento` por cada línea coincidente. `N` corresponde al listado de ese momento, por lo que `fnote -o N` permite abrir la nota. `TEXTO` no puede estar vacío ni contener saltos de línea; usa comillas si contiene espacios.

`N` es un número entero positivo obtenido de `fnote -l`. Las opciones de listado, apertura y búsqueda no se combinan.

Para crear una nota con nombre o capturar un comando nuevo, entrecomilla los argumentos que contengan espacios. `--open` abre la nota ya guardada en la ventana de Nieves; fuera de ella utiliza `$EDITOR` o `nano`. Sin `--open`, la nota queda guardada sin abrirse:

```sh
fnote -c "notas rapidas"
fnote -e "make test"
fnote -c "node" -e "npm install" --open
fnote --capture --command "make test"
fnote --capture --open -- make test
```

El nombre indicado con `-c` se usa para el archivo Markdown de la nota; no puede contener barras ni caracteres de control. Si ya existe, se informa del error sin sobrescribirla ni ejecutar el comando. Sin `-c`, la captura usa un nombre automático con fecha. La captura ejecuta el texto con `/bin/sh`, muestra juntas la salida normal y los errores mientras se producen y guarda texto sin secuencias de color. La nota se asocia al directorio actual y su contenido comienza con el proyecto y la fecha, que también son buscables. Después se puede encontrar con `fnote -l` o `fnote -f TEXTO`. No recupera la salida de comandos ya terminados. La nota se limita a 10 MB: el resto se sigue mostrando, pero se recorta del archivo y se avisa. Los programas capturados no ven una terminal en su salida y pueden cambiar su formato o colores. La salida puede contener datos sensibles y se guarda en un archivo privado (`0600`).

Se devuelve el código del comando; si el comando tuvo éxito pero fallan la captura, el guardado o la apertura solicitada, se devuelve un error. Con `--capture -- ...`, los argumentos posteriores a `--` se pasan como argumentos literales; para operadores de shell usa la forma entrecomillada con `-e` o `--command`.

Al abrir una nota dentro de Nieves Terminal se usa el editor gráfico. Fuera de la ventana se usa `$EDITOR` o `nano`; con `fnote` sin opciones, una nota nueva se conserva como borrador y se muestra su ruta al cerrar el editor.

## req

Envía peticiones HTTP y trabaja con archivos REST.

```text
req [-s] MÉTODO URL [-H CABECERA] [-d CUERPO]
req -r ARCHIVO [--list | --all | --request NOMBRE]
req -e [ARCHIVO]
req -l [-n N | ID [-s] | --clear]
req -h | --help
```

`-H` añade cabeceras y `-d` un cuerpo. `-r` lista las peticiones de un archivo; `--all` las ejecuta en orden y `--request` ejecuta solo la nombrada, sin sus dependencias. `-e` abre el editor REST. `-l` o `--history` consulta el historial; `ID -s` reenvía una entrada y `--clear` lo borra, ambos con confirmación. En peticiones directas, `-s` no cambia la salida.

```sh
req GET https://api.example.com/users
req POST https://api.example.com/users -H 'Content-Type: application/json' -d '{"name":"Ana"}'
req -r api.rest --all
req -e api.rest
```

La respuesta se limita a 2 MB. La CLI y los archivos de respuesta guardados pueden revelar secretos; el filtrado del panel y del historial no es completo. Evita credenciales literales y revisa las salidas antes de compartirlas. Consulta la [referencia de req](req-reference.md) para el formato REST, historial, editor y detalles de seguridad.

## Opciones de inicio

Estas opciones se pasan al iniciar `./build/nieves-terminal` o `./build/nieves-shell`; no son subcomandos de `profile`:

| Opción                                         | Descripción                                                                     |
| ---------------------------------------------- | ------------------------------------------------------------------------------- |
| `--profile NOMBRE`, `--p NOMBRE` o `-p NOMBRE` | Inicia la instancia con el perfil indicado, sin cambiar la selección recordada. |
| `--save-profile NOMBRE` o `--sp NOMBRE`        | Guarda el tema actual como perfil nuevo y termina.                              |
| `--list-profiles` o `--lp`                     | Lista los perfiles guardados y termina.                                         |
| `--delete-profile NOMBRE` o `--dp NOMBRE`      | Elimina el perfil guardado indicado y termina, sin pedir confirmación.          |

Los nombres de perfiles admiten letras ASCII, números, guiones y guiones bajos; `default` y `config` son nombres reservados. Guardar no sobrescribe un perfil existente.

La shell de consola también admite `--help` o `-h` para mostrar su ayuda y `--version` para mostrar la versión:

```sh
./build/nieves-terminal --profile trabajo
./build/nieves-shell --help
```

Para invocar `req` directamente desde otra shell, sin iniciar una sesión interactiva de Nieves, utiliza `./build/nieves-shell --req` seguido de los argumentos de `req`, por ejemplo `./build/nieves-shell --req GET https://api.example.com/users`.
