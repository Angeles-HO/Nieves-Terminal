# Ideas para Nieves Terminal

## Punto de partida

Nieves ya tiene una ventana GTK 4 con VTE, una shell propia y módulos en C. Actualmente ofrece:

- `theme.conf` para colores, fuente, tamaño de ventana y partes del prompt.
- Historial persistente, sugerencias y autocompletado de comandos y rutas.
- Copiar y pegar, edición de línea, señales `Ctrl+C` y `Ctrl+D`.
- `icat` para mostrar imágenes, con representación alternativa fuera de la ventana gráfica.
- Comandos externos mediante `/bin/sh` o Bash con `~/.bashrc_nt`.

El tema de usuario tiene prioridad sobre el del directorio de trabajo. El autocompletado admite nombres con espacios y caracteres especiales, sin interpretar expansiones de la shell. VTE usa una sola fuente y tamaño para todo el texto de la terminal.

## Prioridad 1: hacer más cómoda la base

1. **Autocompletado de rutas (implementado):** admite espacios y caracteres especiales con escape adecuado, con pruebas para archivos, directorios y rutas relativas. No ejecuta texto al completar.
2. **Configuración predecible (implementada):** ubicación de usuario estable y prioridad clara frente al `theme.conf` del directorio actual, con compatibilidad y avisos ante valores inválidos.
3. **Perfiles visuales (implementado):** guardar, listar y elegir perfiles con los ajustes ya soportados, como colores, fuente y tamaño de ventana. La selección se realiza al iniciar.
4. **Preferencias con vista previa (implementado):** editar el perfil desde GTK, aplicar cambios sin reiniciar cuando sea posible y permitir cancelar o restaurar valores. No prometer fuentes o tamaños distintos por sección del prompt. Que se pueda cambiar y mostrar los cambios, pero si no se le da a aplicar no sea efectivo. y si se cancela vuelva al estado anterior.

## Prioridad 2: herramientas para el trabajo diario

- **Monitor del sistema (implementado):** `mon` muestra CPU, memoria, GPU, sistema y procesos mediante `/proc` y `/sys`.
- **`open`:** abrir un archivo o carpeta con la aplicación predeterminada del escritorio. Validar argumentos y comunicar errores sin interpretar la ruta como un comando de shell.
- **`preview`:** reutilizar `icat` para imágenes y añadir una vista limitada de texto. Evitar imprimir archivos binarios o contenido demasiado grande.
- **Búsqueda en la terminal (implementada):** buscar texto en el contenido visible y scrollback usando las capacidades de VTE, con siguiente y anterior. Más adelante, evaluar búsqueda de archivos o contenido de proyecto como herramienta separada.

## Prioridad 3: sesiones y organización

- **Pestañas:** una sesión y un proceso independientes por pestaña, con directorio propio; confirmar antes de cerrar una sesión con procesos activos. Probar cierre, señales y limpieza de procesos.
- **Paneles divididos:** después de estabilizar pestañas, permitir varias sesiones visibles y navegar entre ellas por teclado.
- **Restauración de sesión:** guardar perfiles y directorios de trabajo; no guardar secretos ni volver a ejecutar comandos automáticamente. La ejecución de comandos guardados debe requerir una acción explícita.
- **Perfiles por proyecto:** permitir configuración visual por directorio con origen y precedencia visibles. No ejecutar comandos ni cargar scripts del proyecto automáticamente.
- **Aviso de comando largo:** notificar cuando un proceso finalice tras un umbral configurable, solo si se puede medir su ciclo de vida de forma fiable y sin incluir secretos en la notificación.
- **Paleta de comandos:** acceder a acciones que ya existan, como copiar, pegar, abrir preferencias o elegir perfil. Añadir pestañas a la paleta cuando estén implementadas.

## Fix

- clear (completado): tarda demasiado en limpiar la pantalla en algunas situaciones; investigar y optimizar su rendimiento.

## Features a implementear

- **Zoom de fuente (implementado):** `Ctrl++` y `Ctrl+-` ajustan la fuente de la pestaña actual.
- **Pegado (implementado):** `Ctrl+Shift+V` pega; `Ctrl+V` no pega.
- **Rutas y URLs clicables (implementado):** `Ctrl+clic` solicita confirmación para abrir enlaces HTTP/HTTPS. Para rutas como `src/main.c:42`, abre la carpeta en el gestor de archivos o en una pestaña si este no está disponible; no abre un editor ni ejecuta el archivo. Las rutas con espacios no se reconocen completas.
-

# Tarea: columna PORTS en la vista detallada (`d`) de `mon`

## Qué mostrar

- Nueva columna `PORTS` en la tabla detallada, antes de `COMMAND`.
- Puertos en escucha del proceso **y de sus descendientes**:
  - TCP en estado LISTEN (`0A`) de `/proc/net/tcp` y `/proc/net/tcp6`.
  - UDP con puerto local ≠ 0 de `/proc/net/udp` y `/proc/net/udp6`.
- Formato: `[:80,:8080]`. UDP con prefijo `u`: `[:80,u:53]`.
  Puertos de un descendiente con `*`: `[:3000,*:5173]`.
  Mismo puerto en IPv4 e IPv6 → una sola entrada. Ordenar de menor a mayor.
- Ancho de columna ~18. Si no entra: `[:80,:8080,+3]`.
- Sin puertos: vacío. Sin permiso para leer `/proc/PID/fd` (procesos de otros
  usuarios): `?`.

## Detalles expandidos (Enter)

- Agregar una línea `ports` con la lista completa, protocolo y dirección:
  `tcp 0.0.0.0:80 · tcp6 [::]:8080 · udp 127.0.0.1:53 (hijo 4120 node)`.

## Cómo resolverlo

- Tabla inodo → (proto, dirección, puerto) a partir de `/proc/net/*`.
- Para cada PID: recorrer `/proc/PID/fd/*`, `readlink`, y quedarse con los `socket:[INODO]`.
- Descendientes: armar el árbol desde el PPID que ya se lee para CHILDREN.

## Rendimiento

- Calcular solo cuando la vista detallada está activa, y solo para las filas visibles
  más sus descendientes.
- Releer `/proc/net/*` una vez por refresco; cachear el resultado de fd por PID +
  starttime y refrescarlo cada 2 ciclos como mínimo.
- `mon` no puede pasar de ~300 ms por refresco con la vista detallada abierta.

## Orden

- `PORTS` se puede seleccionar con Tab/←→ y ordenar por su primer puerto
  (vacío y `?` al final).
- Solo mientras el orden activo sea `PORTS`, escanear los descriptores de todos
  los procesos legibles y marcar `?` los que den EACCES sin reintentar en ese ciclo.
  Repetir como máximo cada 3 segundos o 3 refrescos, lo que sea mayor; entre
  escaneos reutilizar el mapa y releer `/proc/net/*`. Si el escaneo supera 300 ms,
  duplicar el intervalo hasta un máximo de 10 segundos. Hasta completar el primer
  escaneo, mantener el orden anterior y mostrar `ordenando…` en el título, sin
  ordenar con datos parciales. Con otros órdenes, leer solo las filas visibles y
  sus descendientes.

# Tarea: dividir la ventana en dos grupos de pestañas (estilo IDE, máximo 2)

## Modelo

- La ventana tiene 1 o 2 grupos. Cada grupo es un `GtkNotebook` con su propia barra
  de pestañas.
- Con 2 grupos: `GtkPaned` horizontal, izquierda | derecha. Cada grupo muestra su
  pestaña activa, así se ven 2 terminales a la vez.
- No se permite un tercer grupo.
- Todas las notebooks comparten `gtk_notebook_set_group_name` para poder arrastrar
  pestañas entre ellas.

## Crear la división

- Arrastrar una pestaña a la **mitad derecha del área de terminal** cuando hay un solo
  grupo: mostrar una superposición semitransparente sobre esa mitad mientras se
  arrastra; al soltar, crear el grupo derecho con esa pestaña.
  Requiere ≥2 pestañas en el grupo (no se puede dejar un grupo vacío).
- `Ctrl+Shift+E`: mover la pestaña activa al otro grupo (crea la división si no existe).
- Menú contextual de la pestaña / clic derecho: "Mover a la derecha" / "Mover a la izquierda".

## Quitar la división

- Cuando un grupo queda sin pestañas (se cerró la última o se movió al otro grupo),
  se elimina y la ventana vuelve a un solo grupo, sin división.
- Mover todas las pestañas de la derecha a la izquierda (arrastrando o con
  `Ctrl+Shift+E`) quita la división, como en un IDE.

## Mover pestañas sin perder la sesión

- La página de cada pestaña es un contenedor con terminal + barra de búsqueda +
  capa de imágenes de `icat`. Se mueve el contenedor entero.
- Al mover entre grupos hay que retener el widget (`g_object_ref`) antes de sacarlo:
  el `VteTerminal`, su pty y el proceso de la shell **no pueden destruirse ni
  reiniciarse**. Un comando en ejecución (`mon`, `make`, etc.) sigue corriendo.

## Foco y grupo activo

- El grupo activo es el que tiene el foco. Clic en una terminal la activa.
- Indicar el grupo activo: la pestaña activa del otro grupo se ve atenuada.
- `Ctrl+Shift+←` / `Ctrl+Shift+→`: pasar el foco al grupo izquierdo / derecho.
- `Ctrl+Shift+T` y "Nueva pestaña" abren en el grupo activo, en la cwd de su pestaña activa.
- `Ctrl+RePág` / `Ctrl+AvPág` recorren solo las pestañas del grupo activo.
- `Ctrl+W` cierra la pestaña activa del grupo activo.
- `Ctrl+G` desde `mon` abre la pestaña nueva en el mismo grupo que la pestaña de origen.

## Barras de pestañas

- Con 1 grupo: se mantiene la regla actual (barra visible desde 2 pestañas).
- Con 2 grupos: las dos barras siempre visibles (hacen falta para arrastrar), aunque
  algún grupo tenga una sola pestaña.

## Divisor

- Posición inicial 50 %. Se puede arrastrar y se recuerda la proporción mientras la
  ventana sigue abierta.
- Mínimo de 20 columnas por lado.
- Al redimensionar, cada VTE recibe su nuevo tamaño (SIGWINCH a su shell / proceso).

## Cierre

- Cerrar la ventana revisa los procesos activos de todas las pestañas de los dos grupos
  (la misma confirmación que hay hoy).
- Salir de una shell cierra solo su pestaña. Si era la última de su grupo, se quita la
  división. Si era la última de la ventana, se cierra la ventana.

## Pruebas

- Agregar al test de pestañas: dividir, mover una pestaña con un proceso corriendo
  (el PID de la shell no cambia), quitar la división al vaciar un grupo y cerrar con
  2 grupos.
- Actualizar `features.md` (atajos y quitar "Los paneles divididos todavía no están
  implementados") y el README.

## implementacion parte 2

# Tarea: commits por subir/bajar e indicador de entorno en el prompt

## Por subir / por bajar

- Si la rama tiene upstream: `git rev-list --left-right --count HEAD...@{upstream}`.
- Mostrar solo los valores distintos de 0: `(main* ↑1 ↓2)`, `(main ↑3)`.
- Sin upstream: no mostrar nada (no es un error).
- No hacer `git fetch` automático: `↓` refleja el último fetch del usuario.
  Documentarlo.
- HEAD separado: no aplica.
- Opción `git_show_ahead_behind = true|false` (por defecto `true`).
  Colores: `git_ahead_color` / `git_behind_color`, con `git_branch_color` como valor por defecto.

## Tiempo límite

- Todas las consultas de Git del prompt (dirty y ahead/behind) con un límite total
  de ~200 ms. Si se pasa, se omite esa parte del prompt sin bloquear la shell
  (repos enormes, sistemas de archivos de red).

# Tarea: comando `fnote` para notas rápidas en una pestaña de texto

## Uso

    fnote          abre una nota nueva para el proyecto actual
    fnote -l       lista las notas guardadas del proyecto actual
    fnote -o N     abre la nota N de esa lista
    fnote -h       ayuda

## Tipo de pestaña nuevo: nota

- Página del notebook con `GtkTextView` en fuente monoespaciada (la del perfil),
  en lugar de `VteTerminal`. Título de la pestaña: `📝 nota · <proyecto>`;
  agregar `●` si hay cambios sin guardar.
- Pegar con Ctrl+V conserva el texto tal cual (saltos de línea, tabulaciones).
  Nunca se ejecuta nada.
- `Ctrl+S` guarda. `Ctrl+F` busca dentro de la nota.
- Límite de 10 MB; si se supera, avisar y no aceptar más texto.

## Dónde se abre

- Lo pide la shell a la ventana por el socket existente, con un comando nuevo:
  `note cwd=<ruta>` (y `note file=<ruta>` para `-o`).
- Por defecto, en el grupo derecho de la vista dividida: si no hay división,
  la crea; si ya existe, agrega la pestaña ahí.
  Opción `fnote_open = split|tab` en `nieves.conf`.
- Fuera de la ventana de Nieves (sin `NIEVES_SOCKET`): abrir el borrador con `$EDITOR`
  (si no está definido, `nano`).

## Persistencia

- Borrador automático cada ~2 s, si hubo cambios, en
  `$XDG_CACHE_HOME/nieves-terminal/fnote/<id>.md`, para no perder la nota ante
  un cierre inesperado. Al abrir Nieves, si quedan borradores huérfanos, ofrecer
  recuperarlos.
- Ubicación final por defecto:
  `<Escritorio>/<basename(cwd)>-fnote/<AAAA-MM-DD_HH-MM-SS>.md`.
  El Escritorio se obtiene con `g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP)`
  (respeta "Escritorio" en español). Crear la carpeta solo al guardar.
  Configurable con `fnote_dir` (en ese caso: `<fnote_dir>/<basename(cwd)>-fnote/…`).
- Primera línea del archivo guardado: `<!-- fnote: <ruta cwd completa> -->`, para
  distinguir proyectos que tienen el mismo nombre de carpeta.
  `fnote -l` filtra por esa ruta.

## Al cerrar (pestaña, Ctrl+W o ventana)

- Nota vacía o sin cambios desde el último guardado: cerrar directamente
  y borrar el borrador.
- Con contenido sin guardar: diálogo **Guardar** / **Descartar** / **Cancelar**,
  mostrando la ruta donde se va a guardar.
  Al cerrar la ventana, un solo diálogo que lista todas las notas pendientes.
- Guardar escribe de forma atómica (archivo temporal + rename) y borra el borrador.

## Integración

- Las pestañas de nota se pueden mover entre grupos como cualquier otra.
- `ws` las guarda como pestañas de nota con su ruta, solo si ya se guardaron
  en disco (los borradores no).

# Tarea: comando `ws` para guardar y restaurar workspaces de Nieves

## Alcance

- Guarda y restaura **la ventana actual de Nieves**: grupos (división izquierda/derecha
  y la proporción), pestañas de cada grupo en orden, la pestaña activa de cada grupo,
  la cwd de cada pestaña, las pestañas de nota con su ruta y, opcionalmente, un
  comando por pestaña.
- Fuera de alcance: aplicaciones de escritorio, posiciones de ventanas, variables
  de entorno, historial y contenido de la pantalla.

## Uso

    ws <nombre>        restaura (pide confirmación si hay comandos)
    ws <nombre> -y     restaura sin preguntar
    ws -s <nombre>     guarda la ventana actual (falla si ya existe)
    ws -s <nombre> -f  sobrescribe
    ws -l              lista: nombre · pestañas · grupos · comandos · fecha
    ws -i <nombre>     muestra el contenido sin ejecutar nada
    ws -rm <nombre>    elimina (pide confirmación s/n)
    ws / ws -h         ayuda

- Nombres: las mismas reglas que los perfiles (ASCII, números, `-`, `_`).
  Un nombre que empieza con `-` no es válido.
- Autocompletado con Tab de los nombres guardados.

## Guardado (`-s`)

- Para cada pestaña de terminal: cwd (OSC 7 / `/proc/PID/cwd` de la shell).
  Si en primer plano hay un proceso distinto de la shell (`tcgetpgrp`), proponer
  su línea de comando como comando de la pestaña.
- Antes de escribir, mostrar la lista de comandos detectados y preguntar:
  `Guardar comandos? [t]odos / [n]inguno / [e]legir`. Con `e`, uno por uno (s/n).
- Si un argumento parece contener un secreto (`-p<algo>`, `--password`, `token=`,
  `key=`, `secret=`), marcarlo con un aviso y, por defecto, no guardarlo.
- Archivo: `$XDG_CONFIG_HOME/nieves-terminal/workspaces/<nombre>.conf` (o
  `~/.config/...`), permisos `0600`, escritura atómica.

## Formato

    [workspace]
    version = 1
    split = true
    ratio = 0.5
    active_group = left

    [tab]
    group = left
    active = true
    type = terminal
    cwd = /home/ezperez/Escritorio/Proyectos/nieves-terminal
    command = make run

    [tab]
    group = right
    type = note
    file = /home/ezperez/Escritorio/nieves-terminal-fnote/2026-11-26_14-02-11.md

## Restauración (`ws <nombre>`)

- Por defecto abre una **ventana nueva** con el layout guardado.
  Opción `ws_open = window|replace` (`replace` reemplaza las pestañas de la ventana
  actual, solo si ninguna tiene procesos activos; si alguna tiene, avisa y usa una ventana nueva).
- Si hay comandos: mostrar la lista (pestaña · cwd · comando) y pedir `¿Ejecutar? s/n`.
  Con `n`, se abren las pestañas en su cwd sin ejecutar nada.
- El comando se escribe en la shell de la pestaña como si se tipeara y se ejecuta,
  así queda en el historial y se puede interrumpir con Ctrl+C.
- Una cwd que no existe: la pestaña abre en HOME y se muestra un aviso en esa pestaña.
- Una nota cuyo archivo no existe: se omite con un aviso.
- Archivo con una versión desconocida o mal formado: error claro, sin abrir nada.
- Pedido a la ventana por el socket: `workspace file=<ruta>`; la ventana lee el
  archivo y valida que esté dentro del directorio de workspaces.

## `-i`

- Muestra el árbol: grupos → pestañas (tipo, cwd o archivo, comando),
  y marca las rutas que ya no existen. No ejecuta nada.

## Pruebas y documentación

- Guardar y restaurar con y sin división, una cwd inexistente, comandos rechazados,
  archivo corrupto, permisos 0600.
- Actualizar `features.md` y el README.
