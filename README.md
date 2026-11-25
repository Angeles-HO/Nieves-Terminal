# Nieves Terminal

Nieves Terminal es una terminal personalizada para desarrolladores que buscan una experiencia de línea de comandos más eficiente y agradable.

Al ser un proyecto reciente primero se encuentra en una fase de desarrollo activa, por lo que se recomienda a los usuarios estar atentos a las actualizaciones y posibles cambios en la funcionalidad. Usar los releases más recientes garantizará que se cuente con las últimas mejoras y correcciones.

## Estructura del Proyecto

nieves-terminal/
├── Makefile
├── .gitignore
├── theme.conf # Colores y estilo visual editable
├── include/
│ ├── app_init.h # Inicialización de ventana y terminal
│ ├── cmd.h # Interfaz de comandos internos
│ ├── theme.h # Estructura de configuración visual
│ └── shell/ # Interfaces de prompt, entrada, historial y comandos
├── src/
│ ├── main.c # Orquestación de la shell y argumentos
│ ├── gui.c # Composición de la ventana GTK/VTE
│ ├── theme.c # Carga de theme.conf
│ ├── shell/ # Prompt, editor, historial y ejecución
│ └── submodules/
│ └── init.c # Inicialización de la GUI y sus recursos
└── modules/
├── registry.c # Registro de módulos internos
└── icat/
└── icat.c # Renderizado de imágenes en terminal

La compilación genera el ejecutable y los objetos dentro de `build/`.

## Tecnologías Utilizadas

- C
- Makefile
- Linux/Unix (para la compilación y ejecución del proyecto)
- Terminal de línea de comandos (para la interacción con Nieves Terminal)
- Configuración de temas y estilos visuales (theme.conf)

## Instalación

Se necesita un compilador de C (por ejemplo, GCC o Clang), Make, GTK 4, VTE y PCRE2. En Linux Mint/Ubuntu, instala las dependencias de desarrollo con:

```sh
sudo apt install build-essential pkg-config libgtk-4-dev libvte-2.91-gtk4-dev libgdk-pixbuf-2.0-dev libpcre2-dev
```

Para revisar las dependencias antes de compilar, ejecuta `./scripts/check-dependencies.sh`. El script consulta los módulos del Makefile, comprueba herramientas y enlace, y analiza los archivos C y sus cabeceras fuera de directorios generados. Resume los faltantes y sugiere paquetes para Debian, Ubuntu y Mint, sin instalar nada. Las cabeceras o módulos que no puede relacionar con un paquete se indican para revisión manual; el preprocesador informa la primera cabecera ausente de cada archivo. Devuelve código 0 si todas las comprobaciones pasan y 1 si hay faltantes o verificaciones pendientes.

Después, desde la raíz del proyecto:

```sh
make
make run
```

`make run` abre la ventana gráfica. `make shell` compila solo la shell de consola, disponible como `./build/nieves-shell`; `make run-shell` la ejecuta. `make clean` elimina los artefactos generados.

## Uso y configuración

Consulta la [guía de funcionalidades](Docs/features.md) para el uso de la terminal, perfiles visuales, opacidad, alias y configuración.

## Contribución

Si deseas contribuir al desarrollo de Nieves Terminal, puedes hacerlo a través de pull requests en el repositorio. Asegúrate de seguir las guías de estilo y las mejores prácticas establecidas en el proyecto. Tu participación ayudará a mejorar la terminal y a enriquecer la experiencia de todos los usuarios.

## Licencia

Nieves Terminal se distribuye bajo la licencia MIT. Consulta el archivo LICENSE para más detalles sobre los términos y condiciones de uso.

## Contacto

Si tienes preguntas, sugerencias o deseas ponerte en contacto con los desarrolladores de Nieves Terminal, puedes hacerlo a través de los medios proporcionados en el repositorio, como la sección de issues o el correo electrónico de contacto.

## Agradecimientos

Queremos agradecer a todos los desarrolladores y colaboradores que han contribuido al proyecto, así como a la comunidad de usuarios que brinda retroalimentación y apoyo constante. Su participación es fundamental para el crecimiento y mejora de Nieves Terminal.
Además, agradecemos a las comunidades de código abierto y a los creadores de herramientas que han inspirado y facilitado el desarrollo de Nieves Terminal. Su trabajo ha sido invaluable para la creación de esta terminal personalizada.
Finalmente, agradecemos a todos los usuarios que han probado Nieves Terminal y han proporcionado comentarios valiosos. Su apoyo y sugerencias son esenciales para seguir mejorando y ofreciendo una experiencia de terminal de alta calidad.
Esperamos seguir contando con su apoyo y colaboración en futuras versiones de Nieves Terminal. ¡Gracias por ser parte de esta comunidad!
