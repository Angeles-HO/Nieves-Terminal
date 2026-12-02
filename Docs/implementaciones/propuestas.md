# Propuestas

Ideas que encajan con la filosofía del proyecto: comandos propios, integración con la ventana y salida compatible fuera de Nieves.

- `!`: necesita definirse mejor.
- `X`: ya existe o no es viable.

## Comandos

### Navegación y archivos

- `z` (!): salto difuso a directorios frecuentes mediante frecency. Por ahora se registran los `cd ruta` interactivos y los saltos exitosos con `z`, con su timestamp; `z 1h` lista los directorios de la última hora por frecuencia. Cada invocación de `z` elimina las visitas de más de 24 horas, sin proceso en segundo plano ni límite de cantidad. Queda por definir la puntuación de frecency.
- `preview`: `icat` ya cubre casi toda la previsualización; lo nuevo sería añadir soporte para PDF.

## Dependencias de integración

Orden de trabajo:

1. Marcas OSC 133 en `nieves-shell` y registro por pestaña en la ventana.
2. Indicadores de estado y notificaciones. La instalación con `.desktop` debe hacerse antes o junto con las notificaciones.
3. Acciones sobre bloques de comandos.

## Marcas OSC 133 y registro por pestaña

- `nieves-shell` emite marcas OSC 133 en cada comando: `A` para el prompt, `C` para el inicio y `D;código` para el fin.
- La ventana registra por pestaña el comando, su inicio, duración y código, y si usó la pantalla alternativa o recibió teclas. Estos datos sirven de base para los indicadores, las notificaciones y las acciones sobre bloques.
- Las pestañas sin marcas, como otra shell o una sesión SSH, solo muestran `●` por salida nueva.

## Indicadores de estado en pestañas y notificaciones

Con cuatro grupos y varias pestañas, los indicadores permitirían seguir comandos de larga duración sin tener que mirar cada pestaña. Se pueden usar los iconos indicados u otros minimalistas.

El estado `cmd_state` de cada pestaña puede ser `idle`, `running`, `ok` o `error`.

### Visibilidad

- `seen(tab)` significa que la pestaña es la página activa de su grupo y la ventana tiene foco.
- Al pasar a `seen`, se limpia `unseen_output` y `ok` o `error` pasa a `idle`.
- Mientras la pestaña está `seen`, no se marca salida nueva ni quedan resultados `ok` o `error` pendientes.

### Indicador

Un único indicador de ancho fijo aparece a la izquierda del título, con prioridad `error > ok > running > unseen_output > nada`.

- Cambiar el marcador de cambios sin guardar de `fnote` y del editor REST de `●` a `*` al final del título, por ejemplo `REST · api.rest *`. Así `●` queda reservado para la actividad.
- Error: `✗` en `status_error_color`. Pulsa tres veces, aproximadamente dos segundos por ciclo, y queda fijo hasta que se vea la pestaña.
- Éxito: `✓` en `status_ok_color`. Tiene la misma animación y se muestra solo si la duración es al menos `status_min_duration`; de lo contrario, pasa a `idle`.
- Comando en ejecución: `◌` fijo en `tab_indicator_color` al 40 % de opacidad. Con salida no vista, usa `tab_indicator_color` y un pulso lento continuo.
- Salida no vista sin comando: `●` fijo en `tab_indicator_color`.
- La señal `contents-changed` de VTE detecta salida nueva con un debounce de 300 ms. Se ignoran los cambios provocados únicamente por un redimensionado.
- El tooltip muestra, por ejemplo, `make test-req · ejecutándose 2m 14s` o `✗ código 2 · 41 s · hace 3 min`.
- `tab_indicators=true|false` activa o desactiva los indicadores. `tab_indicator_animate=true|false` controla la animación; si está desactivada, todos quedan fijos.

### Colores

- Verde y rojo se reservan para los resultados: `status_ok_color` y `status_error_color`. La actividad (`●`, `◌`) usa siempre `tab_indicator_color`, nunca `prompt_color`.
- `tab_indicator_color` es una clave nueva cuyo valor predeterminado es `normal_text_color` al 75 % de opacidad; `◌` sin salida nueva usa el 40 %.
- Al cargar el tema, avisar por stderr si `tab_indicator_color` coincide o es muy parecido a `status_ok_color` o `status_error_color`, según una distancia de color baja.

### Notificaciones

- Al terminar un comando, si la ventana no tiene foco y la duración es al menos `notify_min_duration` (10 s por defecto), enviar una `GNotification` con el título de la pestaña y un texto como `✓ make test (1m 32s)` o `✗ make test · código 2 (41 s)`.
- Al hacer clic en la notificación, enfocar la ventana, el grupo y la pestaña.
- No notificar si el comando usó la pantalla alternativa o recibió teclas mientras corría.
- `notify=unfocused|never`; el valor predeterminado es `unfocused`.

### Pruebas

- Matriz de comando corto o largo, pestaña vista, no vista o visible sin foco, y éxito o error.
- Servidor con salida continua: comprobar que el pulso no se apile ni se acelere.
- Limpieza del estado al ver la pestaña.
- Marcador `*` de cambios sin guardar en `fnote` y REST, sin confundirlo con `●` de actividad.
- Sin notificación para `mon` ni para comandos que recibieron teclas.
- Indicadores con animación desactivada.

## Acciones sobre bloques de comandos

Sobre la base de las marcas OSC 133, tratar cada comando y su salida como una unidad y conectar los bloques con otros módulos:

- Enviar la salida de un bloque a `fnote` con una tecla, por ejemplo un stacktrace o un JSON de respuesta.
- Volver a ejecutar un bloque en otro grupo.
- Buscar solo dentro de la salida de un comando.

Como alternativa explícita para comandos nuevos, `fnote -e "comando"` ejecuta y guarda la salida; `-c "nombre"` permite nombrar la nota y `--open` la abre una vez guardada. No permite recuperar la salida de bloques anteriores.

## Pulido y distribución

- Instalación: `make install` en `/usr/local`, archivo `.desktop` con icono y acciones de Nemo que dejen de apuntar a `build/`. La instalación y el `.desktop` deben estar disponibles antes o junto con las notificaciones para proporcionar el nombre y el icono de la aplicación. Después, preparar un paquete `.deb`.
- Nombre corto: definir `nt` como nombre corto oficial del ejecutable y usarlo de forma coherente en la instalación, la documentación y los comandos.
- Rendimiento: medir y documentar el tiempo de arranque y el consumo de memoria.
- Validación de configuración: `nt --check-config` revisará el tema, los perfiles y `nieves.conf`, e informará de claves desconocidas o valores inválidos.
- Documentación y licencia: completar el archivo `LICENSE` y eliminar el texto genérico del README.

## Descartadas

- `sys`: el resumen del sistema ya está cubierto por `mon`.
- `power`: ya existen herramientas para perfiles de energía y suspensión.
- `translate`: existen alternativas y los servicios de traducción requieren dependencias externas.
- `wiki`: ya existen herramientas de wiki local en Markdown con búsqueda.

## `pinfo`: tipo de proyecto y dependencias

**Estado:** detección y extracción declarativas implementadas, con requisitos JDK derivados de una tabla; la comprobación de herramientas instaladas sigue pendiente. Los ejemplos de comprobaciones y la sintaxis propuesta para requisitos de esta sección describen trabajo futuro; el comportamiento implementado se documenta en [Comandos](../commands.md#pinfo).

### Objetivo

Identificar los tipos de proyecto presentes en un directorio, sus tecnologías y requisitos, y comprobar qué herramientas están instaladas y cumplen las versiones declaradas. Un proyecto puede combinar varios tipos: por ejemplo, JHipster con Spring Boot, Java y una aplicación Node. Las detecciones y comprobaciones se definen mediante reglas modulares, de modo que se puedan añadir tipos sin modificar el código del comando.

El análisis es informativo: no instala dependencias, no modifica el proyecto ni ejecuta sus scripts.

### Uso

```text
pinfo [DIR]                         Analiza DIR; por defecto, el directorio actual.
pinfo -v|--verbose [DIR]            Muestra evidencia de las detecciones.
pinfo -l|--list [--json]            Lista las reglas cargadas y su origen.
pinfo --json [DIR]                  Emite el resultado estructurado.
pinfo -i|--info REGLA               Describe una regla y sus comprobaciones.
pinfo --depth N [DIR]               Limita la profundidad de búsqueda.
pinfo -h|--help                     Muestra la ayuda.
```

`DIR` admite rutas absolutas y relativas, como `.` o `~/ruta/al/proyecto`. `--depth` se puede combinar con el análisis normal, `-v` o `--json`; su valor predeterminado es `1`: raíz y subcarpetas directas. Con `0` solo se analiza la raíz. Una profundidad inválida, opciones incompatibles o argumentos adicionales producen un error de uso.

`-l` lista las reglas cargadas; `-v` añade la evidencia de las detecciones. La evidencia indica archivo y línea cuando es posible identificarlos de forma fiable; si no, indica el archivo sin inventar una línea. `-i` consulta una regla instalada, no un directorio. La ayuda y las opciones siguen las convenciones de [Comandos](../commands.md#opciones-reservadas).

### Resultado y códigos

Ejemplo de resumen para un proyecto con `docker-compose.yml` en la raíz:

```text
Proyecto  JHipster 8.1 (monolito · Angular · JWT · PostgreSQL)
          └─ Spring Boot 3.2.4 · Java 17 · Maven (wrapper detectado)
          └─ Node >=18.19 · npm · Angular 17
Requisitos
  ✓ java      17.0.10    (pide 17, pom.xml)
  ✗ node      16.20.2    (pide >=18.19, package.json)
  ✓ npm       10.2.4
  ⚠ docker    no encontrado (opcional; docker-compose.yml)
Archivos clave  pom.xml · package.json · .yo-rc.json · docker-compose.yml
```

- `✓`: herramienta encontrada y compatible con el requisito conocido; si no hay restricción, se indica que no se ha comparado una versión.
- `✗`: falta una herramienta obligatoria o su versión es incompatible.
- `⚠`: falta una herramienta opcional o no se puede determinar la versión, evaluar la restricción o procesar una regla. No se presenta una comprobación incierta como compatible.
- Colores: éxito, 5xx y 4xx del tema, respectivamente. Sin TTY no se emiten colores.

La evidencia distingue lo declarado por el proyecto de lo detectado en el entorno. Detectar `mvnw` o `gradlew` informa de la existencia del wrapper, pero no demuestra que pueda ejecutarse ni que sus dependencias estén descargadas; `pinfo` no lo ejecuta.

| Código | Significado                                                                                   |
| ------ | --------------------------------------------------------------------------------------------- |
| `0`    | No se encontraron requisitos obligatorios ausentes o incompatibles; puede haber advertencias. |
| `1`    | Error que impide el análisis, por ejemplo un directorio inaccesible.                          |
| `2`    | Uso incorrecto.                                                                               |
| `3`    | Falta una herramienta obligatoria o hay una versión incompatible.                             |

Si no se reconoce ningún proyecto, se informa explícitamente de que no se han comprobado requisitos. Los fallos aislados de reglas se muestran como advertencias y no interrumpen el resto del análisis.

### Salida JSON

`--json` produce un único objeto sin colores ni secuencias de terminal, también en una TTY. Incluye `version: 1`, el directorio analizado, las detecciones, los requisitos con su estado y evidencia, y las advertencias. Las comprobaciones no evaluables se identifican como tales, sin atribuirles compatibilidad. Ante un error incluye `error` y `code`, igual al código de salida; puede incluir resultados parciales. Los datos se mantienen estructurados, sin depender del texto presentado en pantalla.

### Reglas declarativas

Las reglas incluidas se instalan en `share/nieves-terminal/pinfo/*.ini`. Las reglas del usuario se leen después desde `$XDG_CONFIG_HOME/nieves-terminal/pinfo/*.ini` o `~/.config/nieves-terminal/pinfo/*.ini`; una regla de usuario puede reemplazar una incluida con el mismo `id`. **Nunca se cargan reglas desde el proyecto analizado.**

Cada regla declara su identificador, nombre, archivos o patrones de detección, datos extraídos, reglas relacionadas y comprobaciones. Los patrones de detección son alternativos: basta una coincidencia. Las reglas relacionadas permiten combinar tecnologías, pero no deben convertir una herramienta opcional en obligatoria sin evidencia de que ese proyecto la necesita.

Ejemplo orientativo para Node.js:

```ini
[rule]
id = node
name = Node.js
detect = package.json

[version]
node = json:package.json:engines.node | text:.nvmrc | text:.node-version

[require.node]
argv = node --version
parse = v(\d+\.\d+\.\d+)
range = ${version.node}

[tool.npm]
when = package-lock.json

[tool.yarn]
when = yarn.lock
```

Las alternativas de extracción se prueban en el orden indicado. Los extractores implementados son `regex:ARCHIVO:PATRÓN`, `json:ARCHIVO:ruta.con.puntos`, `xml:ARCHIVO:/ruta` y `properties:ARCHIVO:clave`; `text` sigue siendo una propuesta. El extractor XML usa un subconjunto de XPath sobre GMarkup y resuelve propiedades Maven locales `${propiedad}`. Los extractores conservan la procedencia y la línea para `-v` cuando puedan determinarla.

Las restricciones admiten versiones exactas y operadores como `>=`, `^`, `~` y `x` cuando correspondan al ecosistema. Una sintaxis o comparación no soportada se marca como no verificable, no como compatible. Cuando existan varias fuentes con requisitos distintos, el resultado debe mostrar su procedencia y no ocultar el conflicto.

Las comprobaciones de `argv` ejecutan únicamente programas encontrados en `PATH`, sin pasar por una shell. Cada proceso tiene un límite de dos segundos. Los resultados se pueden guardar en caché durante la sesión, invalidándolos al cambiar las condiciones que afectan a la resolución, como `PATH` o el directorio de trabajo. Una regla inválida se informa con su archivo y línea cuando esté disponible y se ignora; un fallo o timeout de comprobación solo afecta a esa línea.

### Reglas incluidas en la primera versión

- `java-maven`: `pom.xml`, propiedades `java.version` o `maven.compiler.release` y detección de `mvnw`.
- `java-gradle`: `build.gradle` o `build.gradle.kts`, `sourceCompatibility` o toolchain y detección de `gradlew`.
- `spring-boot`: parent o plugin Maven/Gradle y su versión, cuando sea identificable.
- `node`: `package.json`, `engines`, `.nvmrc` o `.node-version`; npm, yarn o pnpm según los lockfiles.
- `angular` y `react`: dependencias declaradas en `package.json`.
- `jhipster`: `.yo-rc.json`, versión, tipo de aplicación, autenticación, base de datos y cliente; relaciona Spring Boot y Node cuando corresponda.
- `docker-compose`: archivos Compose y comprobación de `docker` y `docker compose` como herramientas opcionales.
- `c-make`: `Makefile` o `CMakeLists.txt`; gcc/clang, make y pkg-config según la evidencia disponible.
- `python`: `pyproject.toml`, `requirements.txt` o `.python-version`.

La detección de un archivo no garantiza por sí sola que todas las herramientas asociadas sean obligatorias ni permite atribuir una versión que no esté declarada o no se pueda determinar.

### Pruebas

- Proyectos mínimos por regla, incluido JHipster con front y back, y un monorepo con dos subcarpetas; profundidades `0`, `1` y mayores.
- Versiones compatibles, incompatibles, ausentes y no verificables; `PATH` controlado con ejecutables de prueba y códigos de salida correspondientes.
- Requisitos obligatorios y opcionales; conflictos entre fuentes y evidencia con archivo y línea cuando corresponda.
- Detección de wrappers sin ejecutarlos y ausencia de modificaciones en el proyecto.
- Regla de usuario que reemplaza una incluida, regla mal formada, proyecto con una carpeta `pinfo/` que no debe cargarse y timeout de una comprobación.
- `--json` con `version: 1`, errores estructurados y salida sin colores; ayuda y catálogo de opciones.
