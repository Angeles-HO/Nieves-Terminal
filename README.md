# Nieves Terminal

Nieves Terminal es una terminal para Linux con interfaz GTK 4 y VTE, una shell propia y módulos internos. El proyecto está en desarrollo activo.

## Funcionalidades

- Pestañas y ventanas independientes, con directorio, búsqueda e imágenes por sesión, y hasta cuatro grupos de pestañas visibles.
- Cierre directo de sesiones inactivas y confirmación cuando hay procesos activos o no se puede comprobar su estado.
- Perfiles visuales, preferencias con vista previa y configuración de opacidad.
- Zoom de fuente por pestaña, pegado con `Ctrl+Shift+V` y rutas y enlaces accesibles con `Ctrl+clic`.
- Historial, autocompletado, alias, búsqueda en el contenido de la terminal y prompt con información de Git.
- `icat` para imágenes, `preview` para imágenes y PDF, `z` para directorios visitados, `fnote` para notas y `mon` para métricas y procesos.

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
sudo apt install build-essential pkg-config libgtk-4-dev libvte-2.91-gtk4-dev libgtksourceview-5-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libpcre2-dev libsoup-3.0-dev libjson-glib-dev
```

Para revisar las dependencias antes de compilar, ejecuta `./scripts/check-dependencies.sh`. El script consulta los módulos del Makefile, comprueba herramientas y enlace, y analiza los archivos C y sus cabeceras fuera de directorios generados. Resume los faltantes y sugiere paquetes para Debian, Ubuntu y Mint, sin instalar nada. Las cabeceras o módulos que no puede relacionar con un paquete se indican para revisión manual; el preprocesador informa la primera cabecera ausente de cada archivo. Devuelve código 0 si todas las comprobaciones pasan y 1 si hay faltantes o verificaciones pendientes.

Después, desde la raíz del proyecto:

```sh
make
make run
```

`make run` abre la ventana gráfica. `make shell` compila solo la shell de consola, disponible como `./build/nieves-shell`; `make run-shell` la ejecuta. `make clean` elimina los artefactos generados.

Para instalar el ejecutable `nt`, su archivo de escritorio y el icono en `/usr/local`, ejecuta `sudo make install`. Puedes cambiar el destino con `PREFIX`, o preparar un árbol de paquetes sin privilegios con `make install DESTDIR=/ruta/temporal`. `preview` necesita `pdftoppm` de Poppler para los PDF.

## Uso y configuración

Con una sola pestaña, usa `Ctrl+Shift+T` o el menú contextual para abrir otra. `Ctrl+Shift+N` abre una ventana y `Ctrl+W` cierra la pestaña activa. La [guía de funcionalidades](Docs/features.md) describe los demás atajos, perfiles, alias y configuración.

Cada instancia usa un único socket privado en `$XDG_RUNTIME_DIR/nieves/app-<pid>.sock` para sus ventanas. La shell recibe `NIEVES_APP_SOCKET` y un `NIEVES_TAB_ID` estable por terminal; el servidor comprueba las credenciales del cliente y rechaza los ID de pestañas cerradas. `NIEVES_IMAGE_SOCKET` es un alias de la misma ruta, no un socket adicional. Si el directorio runtime no es privado o el socket no puede crearse, la aplicación no abre ventanas.

`scrollback_lines` controla las líneas de historial de cada terminal: por defecto son 10000, `0` lo desactiva y se admiten valores hasta 10000000. Se puede guardar en el perfil del tema.

Para editar peticiones HTTP, ejecuta `req -e [archivo.rest]` dentro de Nieves o selecciona «Nueva pestaña REST» en el menú contextual. Envía la petición actual con `Ctrl+Enter` o el margen; `Ctrl+Shift+Enter` ejecuta todas en orden y solicita confirmación para métodos distintos de GET y HEAD. `Esc` cancela el envío. El panel mantiene hasta 20 respuestas y permite copiar el cuerpo o una plantilla curl con valores de cabecera y cuerpo sustituidos por variables. Fuera de Nieves, `req -e` usa `$EDITOR`.

El editor intenta ocultar los valores conocidos de `.env` y `$processEnv`, pero no puede identificar todas sus posibles transformaciones ni secretos escritos directamente: revisa las respuestas y el curl antes de compartirlos. Las dependencias entre peticiones todavía deben ejecutarse manualmente.

## Pruebas

Desde la raíz del proyecto:

```sh
make test-prompt
make test-mon
make test-image-overlay
make test-fnote
make test-fnote-gui
make test-req
make asan
```

`make asan` compila en `build-asan` y ejecuta las pruebas C y de shell con AddressSanitizer y LeakSanitizer; no incluye las pruebas gráficas.

La prueba gráfica requiere una pantalla disponible; sin ella puede omitirse. Para ejecutar específicamente el ciclo de vida de pestañas con Xvfb instalado:

```sh
G_DEBUG=fatal-criticals NIEVES_TEST_TABS_ONLY=1 xvfb-run -a make test-image-overlay
G_DEBUG=fatal-criticals xvfb-run -a make test-fnote-gui
```

Para medir una carga simultánea aislada en Linux:

```sh
G_DEBUG=fatal-criticals xvfb-run -a make test-performance
```

Ejecuta tres rondas en una aplicación: dos ventanas con cuatro grupos cada una, ocho terminales, dos compilaciones, notas, capturas `fnote` y peticiones REST locales. Comprueba los resultados y muestra RSS del proceso gráfico, suma de RSS del árbol de procesos, descriptores, tiempos y tiempo máximo de despacho observado. Compara el RSS tras cerrar las ventanas en las rondas 1 y 3; esta diferencia por sí sola no demuestra una fuga. La suma de RSS incluye memoria compartida contada más de una vez; el máximo de despacho no es una medición de latencia de fotogramas. En glibc se muestra además el RSS después de `malloc_trim` como diagnóstico, sin aplicarlo a la aplicación; se llama entre rondas, por lo que las condiciones del asignador pueden diferir. Los archivos de prueba quedan en los directorios temporales indicados por `artifacts`.

## Licencia

El proyecto indica que usa la licencia MIT, pero actualmente no incluye un archivo LICENSE en la raíz del repositorio.
