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

- clear: tarda demasiado en limpiar la pantalla en algunas situaciones; investigar y optimizar su rendimiento.
