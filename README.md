# Nieves Terminal

Nieves Terminal es una terminal para Linux con interfaz GTK 4 y VTE, una shell propia y módulos internos. El proyecto está en desarrollo activo.

## Funcionalidades

- Pestañas y ventanas independientes, con directorio, búsqueda e imágenes por sesión, y hasta dos grupos de pestañas visibles.
- Cierre directo de sesiones inactivas y confirmación cuando hay procesos activos o no se puede comprobar su estado.
- Perfiles visuales, preferencias con vista previa y configuración de opacidad.
- Zoom de fuente por pestaña, pegado con `Ctrl+Shift+V` y rutas y enlaces accesibles con `Ctrl+clic`.
- Historial, autocompletado, alias, búsqueda en el contenido de la terminal y prompt con información de Git.
- `icat` para imágenes y `mon` para métricas y procesos. Desde `mon` puedes abrir la carpeta del ejecutable o el directorio de trabajo de un proceso.

Consulta la [guía de funcionalidades](Docs/features.md) para detalles, límites y atajos.

## Estructura del proyecto

```text
nieves-terminal/
├── Docs/            Guía de funcionalidades
├── include/         Interfaces de la aplicación y la shell
├── modules/         Registro y módulos icat y mon
├── scripts/         Comprobación de dependencias
├── src/             Ventana, preferencias, shell y temas
├── tests/           Pruebas
├── Makefile
└── theme.conf       Configuración visual
```

La compilación genera el ejecutable y los objetos dentro de `build/`.

## Tecnologías utilizadas

- C, Make y pkg-config.
- Linux, GTK 4, VTE, GLib/GIO, GdkPixbuf y PCRE2.

## Instalación

Se necesita un compilador de C (por ejemplo, GCC o Clang), Make, GTK 4, VTE y PCRE2. En Linux Mint/Ubuntu, instala las dependencias de desarrollo con:

```sh
sudo apt install build-essential pkg-config libgtk-4-dev libvte-2.91-gtk4-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libpcre2-dev
```

Para revisar las dependencias antes de compilar, ejecuta `./scripts/check-dependencies.sh`. El script consulta los módulos del Makefile, comprueba herramientas y enlace, y analiza los archivos C y sus cabeceras fuera de directorios generados. Resume los faltantes y sugiere paquetes para Debian, Ubuntu y Mint, sin instalar nada. Las cabeceras o módulos que no puede relacionar con un paquete se indican para revisión manual; el preprocesador informa la primera cabecera ausente de cada archivo. Devuelve código 0 si todas las comprobaciones pasan y 1 si hay faltantes o verificaciones pendientes.

Después, desde la raíz del proyecto:

```sh
make
make run
```

`make run` abre la ventana gráfica. `make shell` compila solo la shell de consola, disponible como `./build/nieves-shell`; `make run-shell` la ejecuta. `make clean` elimina los artefactos generados.

## Uso y configuración

Con una sola pestaña, usa `Ctrl+Shift+T` o el menú contextual para abrir otra. `Ctrl+Shift+N` abre una ventana y `Ctrl+W` cierra la pestaña activa. La [guía de funcionalidades](Docs/features.md) describe los demás atajos, perfiles, alias y configuración.

## Pruebas

Desde la raíz del proyecto:

```sh
make test-prompt
make test-mon
make test-image-overlay
```

La prueba gráfica requiere una pantalla disponible; sin ella puede omitirse. Para ejecutar específicamente el ciclo de vida de pestañas con Xvfb instalado:

```sh
G_DEBUG=fatal-criticals NIEVES_TEST_TABS_ONLY=1 xvfb-run -a make test-image-overlay
```

## Contribución

Si deseas contribuir al desarrollo de Nieves Terminal, puedes hacerlo a través de pull requests en el repositorio. Asegúrate de seguir las guías de estilo y las mejores prácticas establecidas en el proyecto. Tu participación ayudará a mejorar la terminal y a enriquecer la experiencia de todos los usuarios.

## Licencia

El proyecto indica que usa la licencia MIT, pero actualmente no incluye un archivo LICENSE en la raíz del repositorio.

## Contacto

Si tienes preguntas, sugerencias o deseas ponerte en contacto con los desarrolladores de Nieves Terminal, puedes hacerlo a través de los medios proporcionados en el repositorio, como la sección de issues o el correo electrónico de contacto.

## Agradecimientos

Queremos agradecer a todos los desarrolladores y colaboradores que han contribuido al proyecto, así como a la comunidad de usuarios que brinda retroalimentación y apoyo constante. Su participación es fundamental para el crecimiento y mejora de Nieves Terminal.
Además, agradecemos a las comunidades de código abierto y a los creadores de herramientas que han inspirado y facilitado el desarrollo de Nieves Terminal. Su trabajo ha sido invaluable para la creación de esta terminal personalizada.
Finalmente, agradecemos a todos los usuarios que han probado Nieves Terminal y han proporcionado comentarios valiosos. Su apoyo y sugerencias son esenciales para seguir mejorando y ofreciendo una experiencia de terminal de alta calidad.
Esperamos seguir contando con su apoyo y colaboración en futuras versiones de Nieves Terminal. ¡Gracias por ser parte de esta comunidad!

Tests
