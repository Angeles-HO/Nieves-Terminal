# Nieves Terminal

Nieves Terminal es una terminal para Linux con interfaz GTK 4 y VTE, una shell propia y módulos internos. El proyecto está en desarrollo activo.

## Funcionalidades

- Pestañas y ventanas independientes, con directorio, búsqueda e imágenes por sesión, y hasta cuatro grupos de pestañas visibles.
- Cierre directo de sesiones inactivas y confirmación cuando hay procesos activos o no se puede comprobar su estado.
- Perfiles visuales, preferencias con vista previa y configuración de opacidad.
- Zoom de fuente por pestaña, pegado con `Ctrl+Shift+V` y rutas y enlaces accesibles con `Ctrl+clic`.
- Historial, autocompletado, alias, búsqueda en el contenido de la terminal y prompt con información de Git.
- `icat` para imágenes, `preview` para imágenes y PDF, `z` para directorios visitados, `fnote` para notas y `mon` para métricas y procesos.
- Nex incluye una consola rápida con `Ctrl+X`, fijada a la carpeta abierta al iniciarla. Ejecuta comandos no interactivos y muestra su salida; `Ctrl+C` cierra Nex sin cerrar la terminal y termina el comando activo.
- `iav` para reproducir e inspeccionar audio y video. Nex muestra metadatos y pósteres sin reproducir automáticamente; con el foco en la vista previa, Espacio o `k` reproduce o pausa, las flechas buscan o ajustan el volumen, `j` y `l` buscan diez segundos, `m` silencia y Esc o `q` detiene y vuelve a la lista.

Consulta la [guía de funcionalidades](Docs/features.md) para detalles, límites y atajos.

## Estructura del proyecto

```text
nieves-terminal/
├── Docs/            Guía de funcionalidades
├── include/         Interfaces de la aplicación y la shell
├── modules/         Registro y módulos icat, fnote y mon
├── scripts/         Comprobación de dependencias
├── src/             Ventana, preferencias, shell y temas
├── tests/           Pruebas
├── Makefile
└── theme.conf       Configuración visual
```

La compilación genera el ejecutable y los objetos dentro de `build/`.

## Tecnologías utilizadas

- C, Make y pkg-config.
- Linux, GTK 4, VTE, GtkSourceView 5, GLib/GIO, GdkPixbuf, PCRE2, libsoup 3 y JSON-GLib.

## Instalación

Se necesita un compilador de C (por ejemplo, GCC o Clang), Make, GTK 4, VTE, GtkSourceView 5, PCRE2, libsoup 3 y JSON-GLib. En Linux Mint/Ubuntu, instala las dependencias de desarrollo con:

```sh
sudo apt install build-essential pkg-config libgtk-4-dev libvte-2.91-gtk4-dev libgtksourceview-5-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libpcre2-dev libsoup-3.0-dev libjson-glib-dev python3-gi python3-cairo gir1.2-gtk-4.0 gir1.2-gdkpixbuf-2.0
sudo apt install gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-tools
```

Para codecs adicionales, como H.264, instala opcionalmente `gstreamer1.0-libav`.

Para revisar las dependencias antes de compilar, ejecuta `./scripts/check-dependencies.sh`. El script consulta los módulos del Makefile, comprueba herramientas y enlace, y analiza los archivos C y sus cabeceras fuera de directorios generados. Resume los faltantes y sugiere paquetes para Debian, Ubuntu y Mint, sin instalar nada. Las cabeceras o módulos que no puede relacionar con un paquete se indican para revisión manual; el preprocesador informa la primera cabecera ausente de cada archivo. Devuelve código 0 si todas las comprobaciones pasan y 1 si hay faltantes o verificaciones pendientes.

Después, desde la raíz del proyecto:

```sh
make
make run
```

`make run` abre la ventana gráfica. `make shell` compila solo la shell de consola, disponible como `./build/nieves-shell`; `make run-shell` la ejecuta. `make clean` elimina los artefactos generados.

Para reconstruir, comprobar e instalar Nieves en `~/.local` sin sobrescribir el tema instalado ni los perfiles, ejecuta:

```sh
./scripts/build-install.sh
```

El script instala el tema del proyecto solo si todavía no existe un tema instalado. Puedes elegir otro destino con `PREFIX=/ruta/absoluta ./scripts/build-install.sh`. Reinicia Nieves para cargar los ejecutables nuevos.

Para instalar el ejecutable `nt`, su archivo de escritorio y el icono en `/usr/local`, ejecuta `sudo make install`. Puedes cambiar el destino con `PREFIX`, o preparar un árbol de paquetes sin privilegios con `make install DESTDIR=/ruta/temporal`. `preview` necesita `pdftoppm` de Poppler para los PDF.

## Uso y configuración

Con una sola pestaña, usa `Ctrl+Shift+T` o el menú contextual para abrir otra. `Ctrl+Shift+N` abre una ventana y `Ctrl+W` cierra la pestaña activa. La [guía de funcionalidades](Docs/features.md) describe los demás atajos, perfiles, alias y configuración.

Arrastra una pestaña al centro de otro grupo para añadirla, o a uno de sus cuatro bordes para dividirlo. Se admiten hasta cuatro grupos en una disposición de 2×2; con cuatro grupos solo se permite añadir al centro. También puedes usar el menú contextual de la pestaña para moverla a otra ventana de la misma instancia o a una nueva. Al soltarla fuera se crea otra ventana, salvo que sea la única pestaña de la ventana original. Las instancias independientes no comparten pestañas.

La pestaña adopta el perfil visual de la ventana de destino; los colores cargados por la shell que ya está ejecutándose permanecen hasta iniciar una shell nueva. En X11 la ventana desprendida se sitúa en el punto de soltado; en Wayland su posición depende del compositor.

Cada instancia usa un único socket privado en `$XDG_RUNTIME_DIR/nieves/app-<pid>.sock` para sus ventanas. La shell recibe `NIEVES_APP_SOCKET` y un `NIEVES_TAB_ID` estable por terminal; el servidor comprueba las credenciales del cliente y rechaza los ID de pestañas cerradas. `NIEVES_IMAGE_SOCKET` es un alias de la misma ruta, no un socket adicional. Si el directorio runtime no es privado o el socket no puede crearse, la aplicación no abre ventanas.

`scrollback_lines` controla las líneas de historial de cada terminal: por defecto son 10000, `0` lo desactiva y se admiten valores hasta 10000000. Se puede guardar en el perfil del tema.

Para editar peticiones HTTP, ejecuta `req -e [archivo.rest]` dentro de Nieves o selecciona «Nueva pestaña REST» en el menú contextual. Envía la petición actual con `Ctrl+Enter` o el margen; `Ctrl+Shift+Enter` ejecuta todas en orden y solicita confirmación para métodos distintos de GET y HEAD. `Esc` cancela el envío. El panel mantiene hasta 20 respuestas y permite copiar el cuerpo o una plantilla curl con valores de cabecera y cuerpo sustituidos por variables. Fuera de Nieves, `req -e` usa `$EDITOR`.

El editor intenta ocultar los valores conocidos de `.env` y `$processEnv`, pero no puede identificar todas sus posibles transformaciones ni secretos escritos directamente: revisa las respuestas y el curl antes de compartirlos. Las dependencias entre peticiones todavía deben ejecutarse manualmente.

Al guardar archivos abiertos, el editor compara el contenido en disco con la versión cargada y comprueba su ETag. Si detecta un cambio, mantiene el archivo externo y el texto en el editor para que se comparen. Esta comprobación no es atómica con la escritura: una modificación simultánea entre ambas todavía podría perderse. Evita editar el mismo archivo desde varios programas a la vez y conserva copias independientes.

## Pruebas

Desde la raíz del proyecto:

```sh
make test-core
```

Este target ejecuta las suites de consola, PTY, red local, Nex, `iav` y catálogo. Necesita Linux con `/proc` visible, sockets Unix y loopback IPv4 disponibles; los fallos no se convierten automáticamente en omisiones. La prueba opcional de 100000 archivos se activa con `NEX_TEST_SCALE=1 make test-fm`.

Antes de una versión importante, mide la prueba de escala por separado:

```sh
NEX_TEST_SCALE=1 PYTHONDONTWRITEBYTECODE=1 /usr/bin/time -v /usr/bin/python3 -m unittest -v tests.test_fm.NexTests.test_large_directory
```

Referencia del 3 de diciembre de 2026: 6,08 s y 62720 KiB de RSS máximo, Linux 7.0.0-44 x86_64, Python 3.12.3 y archivos temporales en ext4; commit base `737878f` con cambios locales sin commit. Se ejecutaron pruebas gráficas al mismo tiempo, por lo que es una referencia bajo carga concurrente. La medición incluye creación y limpieza de archivos; el RSS de `time` no representa la suma simultánea de memoria de todos los procesos.

Para ejecutar suites individuales o gráficas:

```sh
make test-prompt
make test-mon
make test-iav
make test-fm
make test-image-overlay
make test-fnote
make test-fnote-gui
make test-req
make asan
```

`make asan` compila en `build-asan` y ejecuta las pruebas C y de shell con AddressSanitizer y LeakSanitizer; no incluye las pruebas gráficas.

Las pruebas gráficas requieren una pantalla disponible. `test-fnote-gui` y `test-fm-gui` muestran `SKIP` si no hay pantalla; una omisión no equivale a una prueba aprobada. Para ejecutar específicamente el ciclo de vida de pestañas con Xvfb y D-Bus instalados:

```sh
G_DEBUG=fatal-criticals NIEVES_TEST_TABS_ONLY=1 xvfb-run -a make test-image-overlay
G_DEBUG=fatal-criticals NIEVES_TEST_CROSS_DRAG_ONLY=1 xvfb-run -a make test-image-overlay
G_DEBUG=fatal-criticals xvfb-run -a make test-fnote-gui
```

El ciclo entre ventanas usa XTest cuando está disponible. Si no puede simular el desprendimiento fuera de la ventana, prueba en una sesión gráfica real: abre dos ventanas de la misma instancia con una terminal en cada una, anota `echo $$` en ambas y arrastra una pestaña al centro de la otra ventana. Comprueba que se cierra el origen y que ambos PID siguen iguales; arrastra una de las pestañas fuera, comprueba los PID y vuelve a fusionarlas. Verifica también los cuatro bordes, el límite de cuatro grupos y que una segunda instancia independiente no acepte sus pestañas. En Wayland comprueba el desprendimiento sin exigir una posición concreta.

Para comprobar manualmente los permisos del socket, desde una shell de Nieves y con `socat` instalado:

```sh
sudo -u nobody socat - "UNIX-CONNECT:${NIEVES_APP_SOCKET},socktype=5" </dev/null
```

Debe fallar con permiso denegado: el directorio runtime y el socket son privados. `socktype=5` selecciona `SOCK_SEQPACKET`. Esta comprobación solo prueba los permisos del sistema de archivos; la comparación de UID que usa `SO_PEERCRED` se cubre por separado en `test-fnote-gui`. No cambies los permisos de la instancia real para realizar la prueba.

Para medir una carga simultánea aislada en Linux:

```sh
G_DEBUG=fatal-criticals xvfb-run -a make test-performance
```

Ejecuta tres rondas en una aplicación: dos ventanas con cuatro grupos cada una, ocho terminales, dos compilaciones, notas, capturas `fnote` y peticiones REST locales. Comprueba los resultados y muestra RSS del proceso gráfico, suma de RSS del árbol de procesos, descriptores, tiempos y tiempo máximo de despacho observado. Compara el RSS tras cerrar las ventanas en las rondas 1 y 3; esta diferencia por sí sola no demuestra una fuga. La suma de RSS incluye memoria compartida contada más de una vez; el máximo de despacho no es una medición de latencia de fotogramas. En glibc se muestra además el RSS después de `malloc_trim` como diagnóstico, sin aplicarlo a la aplicación; se llama entre rondas, por lo que las condiciones del asignador pueden diferir. Los archivos de prueba quedan en los directorios temporales indicados por `artifacts`.

## Licencia

El código del proyecto se distribuye bajo la [licencia MIT](LICENSE). Las fuentes de iconos incluidas tienen sus propias [licencias](share/nieves-terminal/fonts/LICENSES/).
