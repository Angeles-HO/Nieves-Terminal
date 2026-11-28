# Comandos

Esta guía recoge los comandos propios de la shell de Nieves Terminal. Los demás comandos, como `ls` o `git`, se ejecutan mediante `/bin/sh` o, si está configurado, Bash con `~/.bashrc_nt`; sus opciones dependen de cada programa.

## Comandos básicos

| Comando                  | Descripción                                            |
| ------------------------ | ------------------------------------------------------ |
| `help`                   | Muestra la ayuda y los módulos disponibles.            |
| `exit`                   | Cierra la sesión de la shell.                          |
| `reload` o `nt --reload` | Reinicia la ventana de Nieves en el directorio actual. |

`cd` admite rutas relativas o absolutas y `~`; usa comillas para rutas con espacios. Al cerrar, la shell devuelve el estado del último comando ejecutado; si no se ejecutó ninguno, devuelve `0`. Las líneas vacías y `exit` no cambian ese estado.

Después de compilar, `reload` o `nt --reload` inicia los ejecutables actualizados y cierra la ventana anterior. Solo funciona dentro de Nieves y requiere que la ventana tenga una sola pestaña y ningún proceso activo, para evitar perder otras sesiones o trabajos. Si el arranque falla, la ventana actual permanece abierta. El contenido y el historial visible de la terminal no se conservan; el historial guardado de comandos sí.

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

## killport

`killport PUERTO` busca sockets TCP en escucha y sockets UDP locales para el número de puerto indicado. Si identifica un único proceso dueño, muestra su PID y nombre y pide confirmación; `s` o `y` envía `SIGTERM`, y cualquier otra respuesta cancela. Requiere una terminal interactiva y no usa `SIGKILL`.

No envía señales si hay varios dueños visibles, si algún socket no se puede asociar a un proceso, o si el dueño cambia durante la confirmación. La visibilidad depende de `/proc`, los permisos y el espacio de nombres de red; un descriptor compartido con un proceso inaccesible puede no ser detectable. Protege PID 1 y la propia shell, y requiere soporte de `pidfd` y permisos para enviar la señal. `SIGTERM` puede ser ignorada y no garantiza que el puerto quede libre.

## profile

Gestiona la selección de perfiles visuales desde la shell:

| Comando             | Descripción                                                                          |
| ------------------- | ------------------------------------------------------------------------------------ |
| `profile -l`        | Lista `default`, los perfiles guardados y `config` cuando está disponible.           |
| `profile NOMBRE`    | Aplica el perfil a la ventana y shell actuales y lo recuerda para próximas ventanas. |
| `profile -p NOMBRE` | Forma compatible de `profile NOMBRE`.                                                |

`NOMBRE` puede ser un perfil guardado, `default` o `config` si existe la configuración de usuario. Para guardar o eliminar perfiles, consulta las opciones de inicio más abajo.

Para perfiles llamados `-l` o `-p`, usa `profile -p NOMBRE`, ya que esos argumentos tienen significado especial.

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
fnote [-l | -o N | -f TEXTO | --find TEXTO | -h]
```

| Comando                                 | Descripción                                                       |
| --------------------------------------- | ----------------------------------------------------------------- |
| `fnote`                                 | Abre una nota nueva para el proyecto actual.                      |
| `fnote -l`                              | Lista las notas guardadas del proyecto con sus números y rutas.   |
| `fnote -o N`                            | Abre la nota guardada identificada por el número `N` de la lista. |
| `fnote -f TEXTO` o `fnote --find TEXTO` | Busca texto literal en las notas guardadas del proyecto.          |
| `fnote -h`                              | Muestra la ayuda.                                                 |

La búsqueda distingue mayúsculas y minúsculas y muestra `N:LÍNEA: fragmento` por cada línea coincidente. `N` corresponde al listado de ese momento, por lo que `fnote -o N` permite abrir la nota. `TEXTO` no puede estar vacío ni contener saltos de línea; usa comillas si contiene espacios.

`N` es un número entero positivo obtenido de `fnote -l`. Las opciones no se combinan.

Dentro de Nieves Terminal, la nota se abre en el editor gráfico. Fuera de la ventana se usa `$EDITOR` o `nano`; una nota nueva se conserva como borrador y se muestra su ruta al cerrar el editor.

## req

Envía peticiones HTTP o trabaja con archivos de peticiones REST.

```text
req [-s] MÉTODO URL [-H CABECERA] [-d CUERPO]
req -r ARCHIVO [--list | --all | --request NOMBRE]
req -e [ARCHIVO]
req -l [-n N | ID [-s] | --clear]
req --history [-n N | ID [-s] | --clear]
req -h | --help
```

| Comando                                    | Descripción                                                                                         |
| ------------------------------------------ | --------------------------------------------------------------------------------------------------- |
| `req [-s] MÉTODO URL`                      | Envía una petición HTTP directamente; `-s` se acepta, pero no cambia la salida.                     |
| `-H CABECERA`                              | Añade una cabecera a una petición directa; puede repetirse.                                         |
| `-d CUERPO`                                | Añade un cuerpo a una petición directa.                                                             |
| `req -r ARCHIVO` o `req -r ARCHIVO --list` | Lista las peticiones del archivo sin enviarlas.                                                     |
| `req -r ARCHIVO --all`                     | Ejecuta todas las peticiones en orden; se detiene ante un error o un estado HTTP de 400 o superior. |
| `req -r ARCHIVO --request NOMBRE`          | Ejecuta únicamente la petición nombrada, sin ejecutar sus dependencias.                             |
| `req -e [ARCHIVO]`                         | Abre el editor REST; sin archivo, abre una petición nueva.                                          |
| `req -l [-n N]` o `req --history [-n N]`   | Lista el historial persistente; muestra 20 entradas por defecto, hasta un máximo de 200.            |
| `req -l ID`                                | Muestra una petición guardada y sus metadatos.                                                      |
| `req -l ID -s`                             | Pide confirmación y reenvía la petición si no contiene valores ocultados.                           |
| `req -l --clear`                           | Pide confirmación y borra el historial persistente.                                                 |
| `req -h` o `req --help`                    | Muestra la ayuda.                                                                                   |

`--history` admite las mismas opciones que `-l`. `N` debe estar entre 1 y 200; `ID` puede ser un prefijo inequívoco de al menos ocho caracteres. En una petición directa, `-s` solo se admite antes del método; no suprime los metadatos de respuesta. En `req -l ID -s`, en cambio, solicita el reenvío de la entrada.

Por ejemplo, usa comillas para cabeceras y cuerpos con espacios:

```sh
req GET https://api.example.com/users
req POST https://api.example.com/users -H 'Content-Type: application/json' -d '{"name":"Ana"}'
req -r api.rest --list
req -r api.rest --all
req -r api.rest --request perfil
req -e api.rest
```

En un archivo `.rest`, separa las peticiones con `###`. Las variables se definen con `@nombre = valor` y se usan como `{{nombre}}`. Una petición nombrada con `# @name nombre` puede proporcionar campos de texto de su respuesta JSON a una petición posterior:

```http
@base = https://api.example.com

# @name login
POST {{base}}/login
Content-Type: application/json

{"user":"demo","password":"{{$dotenv PASSWORD}}"}

###
# @name perfil
GET {{base}}/profile
Authorization: Bearer {{login.response.body.token}}
```

`{{$dotenv NOMBRE}}` lee el archivo `.env` del directorio del archivo REST; `{{$processEnv NOMBRE}}` lee el entorno del proceso. Una dependencia no resuelta produce un error: usa `--all` para ejecutarlas en orden o ejecútalas primero en el editor. Las respuestas nombradas permanecen en memoria durante una ejecución de la CLI o la vida de la pestaña del editor; el historial persistente guarda peticiones sin resolver y metadatos, no cuerpos de respuesta.

En la ventana de Nieves, `req -e` abre el editor gráfico: `Ctrl+Enter`, el margen o el enlace sobre cada petición la envían; `Ctrl+Shift+Enter` ejecuta todas y `Esc` cancela el envío. El editor pide confirmación antes de ejecutar todas si alguna usa un método distinto de GET o HEAD. Fuera de la ventana se usa `$EDITOR` o `nano`; sin archivo, se crea uno temporal y se muestra su ruta.

La respuesta se limita a 2 MB. La CLI muestra el cuerpo de texto sin ocultar secretos, y `--list` muestra las URL del archivo. El panel gráfico intenta ocultar valores conocidos de `.env` y `$processEnv`, pero no detecta todas sus transformaciones ni los secretos escritos directamente: revisa las salidas antes de compartirlas.

El panel ofrece un historial de respuestas de la sesión y permite guardar el cuerpo recibido, también si es binario. El archivo guardado contiene los bytes originales, sin ocultar secretos. La shell guarda además los comandos literales en su propio historial: evita escribir credenciales directamente en la línea de comandos.

El historial de peticiones está activado por defecto y se puede desactivar con `req_history=false` en el perfil o en Preferencias. Se guarda con permisos `0600` en `$XDG_STATE_HOME/nieves-terminal/req-history`, o en `~/.local/state/nieves-terminal/req-history`. Agrupa peticiones idénticas y conserva hasta 200. El panel permite insertar entradas del archivo actual sin enviarlas. Al reenviar una entrada de archivo se vuelven a leer sus variables actuales; las dependencias de respuestas anteriores no se ejecutan automáticamente.

En peticiones directas se ocultan cabeceras y campos de nombre sensible; los cuerpos de formato desconocido se ocultan por completo. Una entrada con valores ocultos no se puede reenviar. El filtrado no identifica todos los secretos posibles, y las peticiones de archivos y del editor se guardan tal como están escritas, sin resolver variables: no incluyas credenciales literales en ellas. Los identificadores son hashes de la petición original, incluidos los valores ocultados.

El cuerpo de la CLI va a la salida estándar y el estado a la salida de errores, por lo que `req GET URL | jq .` puede procesar JSON. El color solo se emite en una terminal y se desactiva cuando está definida `NO_COLOR`, incluso si está vacía. Sin color también se eliminan del cuerpo las secuencias de escape recibidas del servidor.

Los colores del editor y del panel pueden configurarse en la pestaña **REST** de Preferencias o mediante las claves `req_*_color` de `theme.conf` y los perfiles. Una clave vacía usa el valor predeterminado del tema.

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
