# Investigación de Text Glow en VTE

## Diagnóstico

La aplicación usa GTK 4 y `vte-2.91-gtk4`. En el entorno de la investigación se observaron GTK 4.14.5, VTE 0.76.0, `GdkX11Display` y `GskNglRenderer`; otros sistemas pueden usar versiones o renderizadores distintos. Sixel no estaba habilitado en esta compilación de VTE.

Cada pestaña contiene una única instancia funcional de VTE dentro de un `GtkOverlay`. El fondo de ventana y las imágenes de Nieves se componen en otras capas; VTE también puede dibujar fondos de celda, selección, cursor y, cuando está disponible, Sixel en su propia representación. El CSS de la terminal deja transparente su fondo GTK, pero VTE aplica su propio color y su alfa según la opacidad de pestaña y el wallpaper. Esta investigación no cambia el fondo, la transparencia ni las animaciones.

La API pública de VTE permite consultar texto, pero no ofrece una capa de glifos rasterizados independiente que reproduzca toda su presentación. En este entorno, la captura GSK contiene nodos `text` con fuente y color para el texto normal, negrita, ANSI, 256 colores y true color. Sin embargo, los caracteres de caja observados aparecen como máscaras con textura. El cursor de bloque incluye un nodo de texto invertido; la selección cambia colores de texto y añade fondos. Los tipos de nodo y su estructura no constituyen una API semántica que identifique de forma fiable glifos, cursor, selección, fondos e imágenes en todas las versiones y renderizadores.

## Experimento

La sonda [test_vte_glow_probe.c](../../tests/test_vte_glow_probe.c) crea un solo VTE sin proceso de terminal. Captura sus nodos y selecciona únicamente los nodos `text` que encuentra en contenedores y transformaciones. Genera una copia desenfocada a 2 px con intensidad del 15 %, la dibuja detrás de la captura original nítida y compara los píxeles. Es una prueba de la estrategia, no una implementación integrada ni un filtro completo de nodos GSK.

## Experimento local de sombra configurable

El parche aislado [vte-single-shadow.patch](vte-single-shadow.patch) parte de VTE 0.76.0 y dibuja una sombra del color efectivo a un desplazamiento diagonal, antes de cada corrida Pango monocroma. No es un halo centrado ni modifica la biblioteca instalada. Se activa al crear el widget con `VTE_LAB_GLOW=1`; `VTE_LAB_GLOW_INTENSITY` acepta enteros de 0 a 100 (predeterminado 15), y `VTE_LAB_GLOW_OFFSET` de 1 a 3 píxeles lógicos (predeterminado 1). Los valores inválidos recuperan el valor predeterminado. Son variables del laboratorio, no opciones de Nieves.

Para reproducirlo se necesitan Meson, Ninja, un compilador C/C++ y las dependencias de desarrollo de VTE, incluida liblz4. Desde la raíz de Nieves, con `LAB` apuntando a un directorio absoluto vacío y `PROJECT` a la raíz del proyecto:

```sh
curl -fL https://download.gnome.org/sources/vte/0.76/vte-0.76.0.tar.xz -o "$LAB/vte.tar.xz"
printf '%s  %s\n' bbce30b8f504370b12d6439c07a82993e97d7e9afe2dd367817cd58ff029ffda "$LAB/vte.tar.xz" | sha256sum -c -
tar -xf "$LAB/vte.tar.xz" -C "$LAB"
patch --fuzz=0 -p1 -d "$LAB/vte-0.76.0" -i "$PROJECT/Docs/implementaciones/vte-single-shadow.patch"
meson setup "$LAB/obj" "$LAB/vte-0.76.0" --buildtype=release -Dgtk3=false -Dgtk4=true -Dgir=false -Dvapi=false -D_systemd=false -Dgnutls=false -Ddocs=false
ninja -C "$LAB/obj" src/libvte-2.91-gtk4.so.0
make -C "$PROJECT" build/test-vte-glow-probe
cd "$PROJECT"
LD_LIBRARY_PATH="$LAB/obj/src" VTE_LAB_GLOW=1 VTE_LAB_GLOW_INTENSITY=15 VTE_LAB_GLOW_OFFSET=1 xvfb-run -a ./build/test-vte-glow-probe
```

La variante sin GnuTLS solo debe recibir datos sintéticos. No instalarla ni modificar el entorno de la sesión habitual. La sonda genera capturas en `build/`; utiliza otro directorio de trabajo con un subdirectorio `build/` si necesitas conservar capturas anteriores.

En esta PC se compiló la variante y se ejecutó la sonda con Cairo bajo Xvfb: las capturas con efecto apagado e intensidad 0 coincidieron, igual que las capturas con intensidad 15 y un valor inválido. Intensidad 50 y desplazamiento 2 generaron imágenes diferentes. Esto verifica los controles en esa escena, no la calidad ni la compatibilidad completa. No se repitió aquí la medición de rendimiento; la prueba virtual anterior en la otra PC mostró un aumento considerable de CPU y no representa el rendimiento GPU real.

La selección suspende el efecto; Minifont y glifos de color no tienen sombra. El dibujo por corrida no garantiza una capa de sombra globalmente ordenada. Sixel, escalas fraccionarias e interacción completa siguen sin validar. Por esas limitaciones y el coste observado, no se integra como preferencia estable.

Ejecutar con una sesión gráfica disponible:

```sh
make test-vte-glow-probe > build/vte-glow-nodes.txt
```

La sonda genera en `build/` las parejas `vte-glow-opaque-original.png` y `vte-glow-opaque-behind.png`, `vte-glow-transparent-original.png` y `vte-glow-transparent-behind.png`, y una pareja equivalente para una pantalla densa. El archivo de salida incluye los nodos, el renderizador y los resultados de la comparación. Las imágenes transparentes deben examinarse sobre un fondo apropiado.

En la ejecución observada:

- Fondo opaco: 0 de 126324 píxeles cambiaron; el fondo de VTE tapa el halo.
- Fondo transparente: 2413 píxeles cambiaron, pero el filtro omite los caracteres de caja y también selecciona el texto del cursor. Los fondos de celda pueden seguir tapando el halo.
- La captura original se vuelve a dibujar nítida, pero esto no garantiza que las zonas antialiasadas con transparencia mantengan su apariencia al componer el halo detrás.
- Tras alimentar 200 líneas, una medición fuera de pantalla de 40 renderizados y descargas de textura tardó 89,54 ms sin halo y 127,73 ms con la composición. Esta medición de una única ejecución no mide escritura continua, latencia interactiva, CPU/GPU, memoria ni varias pestañas; tampoco demuestra que el efecto sea eficiente. Los resultados dependen del entorno y de la carga.
- Con `GSK_RENDERER=cairo`, el fondo opaco también ocultó el halo; una ejecución equivalente tardó 7,14 ms sin halo y 60,94 ms con la composición. No es una comparación controlada entre renderizadores.

La sonda observó selección, cursor, colores y negrita en el árbol gráfico, pero no valida copiado, parpadeo, scroll interactivo, cambio de tamaño, escala de fuente, wallpaper animado ni múltiples pestañas con un efecto integrado. No pudo probar Sixel, ya que el VTE local no lo admite.

## Decisión y alternativas

No se integra ni activa el efecto: la composición ensayada no funciona con el fondo habitual y no aísla todos los caracteres del cursor y otros elementos. Tampoco se aplica un desenfoque general a VTE ni se modifica la configuración estable.

Una solución completa requeriría, por ejemplo, soporte explícito en VTE para obtener una capa de primer plano con los glifos y sus colores, separada de fondos, cursor, selección y Sixel, o una modificación mantenida de su renderizador que proporcione esa separación. Antes de integrar cualquier alternativa habría que validar también caracteres especiales, transparencias, selección, cursor, imágenes, cambios de escala y coste con salida continua. Filtrar tipos de nodos GSK o reconstruir el texto con Pango fuera de VTE no garantiza por sí solo esa equivalencia.

Si una implementación posterior supera esas pruebas, los puntos de integración previsibles son el árbol de pestañas y capas de `src/gui.c`, la aplicación del tema de `src/submodules/init.c`, las estructuras y el parser de `include/theme.h` y `src/theme.c`, la configuración y las preferencias existentes, y las pruebas gráficas. Sus opciones deberían ser independientes, desactivadas por defecto y no alterar las claves de color, fondo u opacidad existentes.

## parte 2

# Deep Technical Research: High-Performance Text Glow / Neon Rendering in GTK4 + VTE

## 1. Objetivo principal

Investigar y determinar si es posible implementar un efecto visual Text Glow / Neon directamente sobre los caracteres de una terminal basada en GTK4 + VTE, priorizando una solución de alto rendimiento, bajo consumo de recursos y mantenimiento sostenible.

No busco simplemente aplicar un desenfoque sobre una captura de pantalla.

Quiero investigar soluciones que permitan generar un halo luminoso alrededor de los caracteres reutilizando, en la medida de lo posible, los recursos y procesos que VTE ya utiliza para renderizar texto.

La característica debe ser opcional, configurable y completamente independiente del sistema actual de temas, colores, fondos y transparencia.

**Prioridad absoluta: minimizar el coste adicional de renderizado sin comprometer la fidelidad visual.**

No asumir que la solución más sencilla de implementar es la más adecuada.

Se espera una investigación profunda de las posibilidades de modificar, extender o complementar el renderizador actual de VTE.

---

## 2. Arquitectura conocida y entorno de referencia

La implementación actual presenta las siguientes características:

- GTK 4.14.5.
- VTE 0.76.0.
- Biblioteca `vte-2.91-gtk4`.
- Entorno observado con `GdkX11Display`.
- Renderizador GSK `GskNglRenderer`.
- Alternativa de renderizado Cairo disponible en el entorno.
- Cada pestaña contiene una única instancia funcional de VTE.
- VTE está integrado dentro de un `GtkOverlay`.
- El fondo de la ventana, las imágenes y otras capas visuales se componen independientemente.
- La transparencia se gestiona mediante la configuración existente y la composición visual de la aplicación.

La aplicación utiliza un sistema de configuración propio para los temas.

La opacidad habitual de trabajo es aproximadamente 90/100. Debe conservarse el comportamiento actual, sin introducir cambios en el fondo ni en la transparencia.

El archivo de configuración predeterminado actualmente contiene `window_opacity=95`, por lo que no se debe asumir que el valor predeterminado y el valor utilizado habitualmente son necesariamente iguales.

### Informe técnico anterior

Existe una investigación previa que debe leerse íntegramente antes de proponer modificaciones:

`text-glow.md`

También existe una sonda experimental:

`tests/test_vte_glow_probe.c`

Puede ejecutarse mediante:

```bash
make test-vte-glow-probe
```

La investigación anterior encontró:

- Los nodos GSK de texto incluyen texto normal, negrita y diferentes colores.
- Algunos caracteres de caja se representan como máscaras con textura.
- El texto invertido del cursor de bloque puede quedar incluido en los nodos de texto.
- La selección altera colores y añade fondos.
- No existe una separación semántica fiable entre todos los elementos de la representación de VTE.
- El fondo opaco oculta completamente el halo generado detrás de la captura.
- Con fondo transparente se modifican algunos píxeles, pero el resultado no representa correctamente todos los caracteres.

Mediciones anteriores:

| Prueba                   |    Tiempo |
| ------------------------ | --------: |
| 40 renderizados sin halo |  89,54 ms |
| 40 renderizados con halo | 127,73 ms |

Esto equivale aproximadamente a un incremento del 42,7 % en esa ejecución concreta.

También se observaron 7,14 ms sin halo y 60,94 ms con halo utilizando Cairo, aunque no fue una comparación controlada entre renderizadores.

Estas mediciones no representan un benchmark interactivo completo. No deben utilizarse como referencia absoluta del rendimiento.

Sixel no estaba disponible en la compilación anterior.

**No repetir la estrategia anterior como si fuera una solución nueva.** Es necesario investigar un enfoque arquitectónico diferente.

---

## 3. Investigación prioritaria: renderizador interno de VTE

Quiero que investigues especialmente el funcionamiento interno de VTE 0.76.0.

No limitar la investigación a la API pública.

Revisar el código fuente de la versión correspondiente e identificar:

1. Cómo VTE transforma los caracteres recibidos en glifos.
2. Cómo utiliza Pango y los mecanismos de rasterización de fuentes.
3. Cómo almacena y reutiliza los glifos.
4. Si existe un atlas, caché de glifos o mecanismo equivalente.
5. Cómo se generan las texturas utilizadas durante el renderizado.
6. Cómo se dibujan los caracteres sobre las celdas.
7. Cómo se gestionan los colores de primer plano y los fondos.
8. Cómo se renderizan los caracteres especiales, combinaciones y caracteres de ancho doble.
9. En qué momento se incorporan el cursor, la selección y las decoraciones.
10. Qué parte del proceso se realiza mediante CPU y cuál mediante GPU.

Identificar las funciones, estructuras y archivos concretos involucrados.

No inventar nombres de funciones ni asumir que una API existe. Toda propuesta debe estar respaldada por código fuente, documentación o experimentación.

---

## 4. Investigar alternativas de renderizado

Analizar las siguientes alternativas y descubrir otras que puedan resultar superiores.

### A. Reutilización de glifos y cachés existentes

Investigar si se puede aprovechar la representación de los glifos que VTE ya tiene almacenada.

La idea sería evitar volver a rasterizar el texto.

Evaluar si es posible generar una representación auxiliar de los glifos que permita aplicar un halo sin reconstruir toda la terminal.

Investigar especialmente:

- Reutilización de máscaras alfa.
- Atlas de glifos.
- Texturas de glifos existentes.
- Cachés por fuente, tamaño, peso y carácter.
- Aplicación dinámica de color sobre máscaras.
- Separación entre geometría del glifo y color final.

Evaluar si el halo puede generarse mediante una pasada adicional de bajo coste sobre los glifos existentes.

### B. Integración en el renderizador de VTE

Investigar la posibilidad de extender el renderizador interno para separar explícitamente:

- Glifos del texto.
- Fondos de las celdas.
- Cursor.
- Selección.
- Decoraciones.
- Imágenes Sixel.

El objetivo sería disponer de una capa de primer plano que represente exclusivamente los caracteres y permita aplicar efectos sin afectar los demás elementos.

Evaluar si esta separación puede implementarse mediante un cambio pequeño y mantenible en VTE, sin modificar la lógica funcional del emulador.

También investigar la posibilidad de mantener un fork reducido o un parche compatible con la versión utilizada.

### C. Shaders y procesamiento GPU

Investigar si se puede implementar el halo mediante shaders sin realizar capturas completas del widget ni descargar texturas a la CPU.

Evaluar:

- Fragment shaders.
- Render nodes personalizados.
- Composición mediante GPU.
- Texturas auxiliares de baja resolución.
- Blur gaussiano separable.
- Filtros de dilatación de máscaras.
- Muestreo de pocos desplazamientos alrededor del glifo.
- Técnicas de glow aproximado.
- Uso de SDF/MSDF si resulta aplicable.
- Composición aditiva o alfa controlada.

No asumir que un blur gaussiano completo es necesario.

Comparar soluciones que produzcan una apariencia convincente mediante menos operaciones de muestreo.

### D. Glow mediante atlas o caché precalculada

Investigar una posibilidad especialmente interesante:

Generar el halo una sola vez por glifo o conjunto de glifos y reutilizarlo durante el renderizado.

El caché debería tener en cuenta los parámetros necesarios, como:

- Fuente.
- Tamaño.
- Peso.
- Estilo.
- Radio del halo.
- Calidad o resolución.

El color podría aplicarse dinámicamente durante la composición, siempre que las máscaras utilizadas permitan conservar los colores originales del terminal.

Analizar la memoria adicional necesaria y el comportamiento cuando cambian las fuentes, el tamaño o los parámetros del efecto.

### E. Alternativas fuera de VTE

Investigar si existe alguna solución externa que permita implementar el efecto sin reemplazar completamente el emulador.

Solo considerar esta posibilidad si conserva la compatibilidad funcional y no introduce una arquitectura considerablemente más compleja.

No proponer reemplazar VTE por otro emulador como primera solución.

---

## 5. Optimización: requisito fundamental

Esta sección es especialmente importante.

No quiero una implementación que aplique un segundo renderizado completo de la terminal cada vez que cambie un carácter.

Investigar mecanismos para evitar trabajo innecesario:

- Caché de glifos.
- Caché de halos.
- Actualización por regiones sucias (dirty regions).
- Invalidación selectiva de caracteres modificados.
- Reutilización de texturas.
- Desenfoque a menor resolución.
- Procesamiento incremental.
- Eliminación de operaciones de lectura GPU-CPU.
- Reducción del número de pasadas de renderizado.
- Evitar asignaciones de memoria por cada actualización.
- Evitar sincronizaciones innecesarias entre CPU y GPU.

Determinar si es posible que el coste adicional dependa principalmente de la cantidad de glifos nuevos o modificados y no del área completa de la terminal.

La solución también debe comportarse correctamente cuando se actualizan muchas líneas continuamente.

### Objetivos de rendimiento

Usar como objetivos iniciales:

- Efecto desactivado: sin coste adicional significativo respecto al renderizador actual.
- Uso habitual con el efecto activado: intentar mantener el incremento de coste por debajo del 5 %.
- Salida densa y continua: intentar mantener el incremento por debajo del 10 %.
- No introducir latencia perceptible al escribir o desplazar la terminal.
- Mantener bajo el consumo de memoria adicional.

Estos porcentajes son objetivos de ingeniería, no resultados que se deban dar por cumplidos sin mediciones.

Si ninguna alternativa consigue estos valores, presentar los resultados reales y explicar el límite técnico alcanzado.

Evaluar también el coste con varias pestañas abiertas, incluso cuando algunas permanecen inactivas.

---

## 6. Fidelidad visual y compatibilidad

El efecto debe aplicarse exclusivamente al texto que corresponda.

Debe conservar:

- Texto original perfectamente nítido.
- Colores ANSI.
- Paleta de 256 colores.
- True color RGB.
- Negrita.
- Fuentes personalizadas.
- Caracteres Unicode.
- Caracteres combinados.
- Caracteres de ancho doble.
- Caracteres de caja.
- Símbolos y emojis.
- Caracteres especiales utilizados por aplicaciones de terminal.

También debe comprobarse:

- Cursor normal.
- Cursor de bloque.
- Cursor parpadeante.
- Selección de texto.
- Copiado.
- Scroll.
- Fondos de celdas.
- Transparencia.
- Wallpaper.
- Redimensionamiento de ventana.
- Cambio de tamaño de fuente.
- Múltiples pestañas.
- Cambio de foco.

Sixel debe considerarse una superficie gráfica independiente. El halo no debe afectar las imágenes.

El cursor y la selección no deben incorporarse accidentalmente al halo. Si se propone un comportamiento diferente para ellos, debe ser configurable y estar documentado.

El efecto no debe modificar la percepción ni el funcionamiento de los colores originales.

---

## 7. Apariencia esperada

La intención visual es conseguir un resplandor discreto alrededor de las letras, no convertir toda la terminal en una pantalla de neón exagerada.

Parámetros conceptuales iniciales:

| Parámetro      | Objetivo                 |
| -------------- | ------------------------ |
| Intensidad     | 15-20 %                  |
| Radio          | 1-3 px                   |
| Color          | Heredado del texto       |
| Texto original | Nitidez completa         |
| Halo           | Detrás de los caracteres |
| Fondo          | Sin modificaciones       |
| Transparencia  | Sin modificaciones       |

El efecto debe respetar los colores que ya utiliza el sistema de temas.

Por ejemplo, si una línea contiene texto verde, cian, amarillo y rojo, cada carácter debe conservar su color y producir su propio halo correspondiente.

No debe convertirse todo el texto en un único color.

---

## 8. Benchmark y metodología de validación

No considerar suficientes las mediciones de 40 renderizados fuera de pantalla utilizadas en la investigación anterior.

Diseñar una prueba reproducible que contemple:

1. Terminal sin efecto.
2. Terminal con efecto.
3. Salida de texto moderada.
4. Salida de texto muy intensa.
5. Texto con muchos colores.
6. Scroll continuo.
7. Varias pestañas.
8. Diferentes tamaños de fuente.
9. Diferentes renderizadores disponibles.

Realizar calentamiento previo y múltiples ejecuciones.

Registrar:

- Tiempo de renderizado.
- p50.
- p95.
- CPU.
- GPU, cuando sea posible.
- Memoria adicional.
- Asignaciones de memoria.
- Cantidad de pasadas de renderizado.
- Transferencias de texturas.
- Comportamiento de la caché.

Separar claramente las mediciones de CPU y GPU.

No presentar una medición aislada como prueba definitiva de rendimiento.

---

## 9. Seguridad arquitectónica y mantenimiento

No se debe:

- Crear una segunda instancia funcional de VTE.
- Lanzar otro proceso de terminal.
- Capturar toda la ventana en cada frame.
- Descargar texturas a CPU continuamente.
- Desenfocar toda la superficie de VTE.
- Alterar el sistema de transparencia.
- Modificar el comportamiento del terminal.
- Introducir dependencias innecesarias.
- Depender de estructuras privadas inestables de GSK sin evaluar su mantenimiento.
- Cambiar el comportamiento estable sin pruebas.

La funcionalidad debe ser opcional y estar desactivada por defecto.

Si necesita un parche en VTE, evaluar expresamente el coste de mantenerlo frente a futuras actualizaciones.

---

## 10. Resultado esperado de la investigación

Quiero una comparación técnica de al menos tres estrategias viables, cuando existan, con los siguientes datos:

| Criterio           | Qué documentar           |
| ------------------ | ------------------------ |
| Arquitectura       | Cómo funciona            |
| Archivos afectados | Ubicación concreta       |
| API                | Pública, privada o nueva |
| GPU                | Operaciones necesarias   |
| CPU                | Trabajo adicional        |
| Memoria            | Cachés y texturas        |
| Rendimiento        | Coste estimado y medido  |
| Compatibilidad     | Limitaciones             |
| Mantenimiento      | Dificultad de actualizar |
| Viabilidad         | Alta, media o baja       |

Ordenar las alternativas por relación entre calidad visual, rendimiento y mantenimiento.

### Entrega final

Presentar:

1. Diagnóstico del renderizador actual.
2. Investigación de las estructuras internas de VTE.
3. Alternativas exploradas.
4. Técnica que consideres más prometedora.
5. Justificación técnica de la elección.
6. Diagrama del flujo de renderizado propuesto.
7. Estimación del impacto en CPU, GPU y memoria.
8. Benchmark comparativo si existe un prototipo viable.
9. Archivos que habría que modificar.
10. Riesgos y limitaciones.
11. Propuesta de implementación incremental.
12. Decisión final: viable, viable con modificaciones en VTE o no recomendable.

Si encuentras una solución prometedora, desarrollar un prototipo aislado en una rama experimental, sin modificar ni integrar todavía la terminal estable.

No es necesario implementar algo a cualquier precio. Una conclusión negativa respaldada por evidencia técnica es preferible a introducir un efecto visual que perjudique la experiencia de uso.

**La pregunta central que debe resolver esta investigación es:**

¿Podemos generar un halo de texto de bajo coste reutilizando el atlas, las máscaras o el proceso de rasterización de glifos que VTE ya utiliza, evitando duplicar el renderizado completo de la terminal?

Priorizar esta investigación antes de explorar soluciones de composición de pantalla completa.

## Resultado de la parte 2

**Decisión: viable visualmente con modificaciones en VTE; no recomendable integrar el prototipo medido.** Sí se puede reutilizar la geometría y solicitar a GTK los mismos glifos sin repetir el _shaping_, sin otra terminal y sin capturar el widget. No se puede obtener desde VTE, mediante API pública, la textura del atlas NGL con las coordenadas del glifo. Y reutilizar la rasterización no hace gratis los nodos, vértices ni la mezcla de los píxeles adicionales: la variante implementada superó ambos presupuestos de pintura.

### Quién posee cada recurso

Fuentes primarias: [tarball oficial VTE 0.76.0](https://download.gnome.org/sources/vte/0.76/vte-0.76.0.tar.xz), [VTE: composición de la terminal](https://github.com/GNOME/vte/blob/0.76.0/src/vte.cc), [fuentes Pango](https://github.com/GNOME/vte/blob/0.76.0/src/fonts-pangocairo.cc), [dibujo GSK](https://github.com/GNOME/vte/blob/0.76.0/src/drawing-gsk.cc), [Minifont](https://github.com/GNOME/vte/blob/0.76.0/src/minifont.cc). Para GTK 4.14.5: [procesador de nodos](https://github.com/GNOME/gtk/blob/4.14.5/gsk/gpu/gskgpunodeprocessor.c), [dispositivo y atlas](https://github.com/GNOME/gtk/blob/4.14.5/gsk/gpu/gskgpudevice.c), [subida y rasterización](https://github.com/GNOME/gtk/blob/4.14.5/gsk/gpu/gskgpuuploadop.c).

1. **Celdas y posición (CPU).** `Terminal::insert_char` alimenta la cuadrícula. `Terminal::draw_rows` recorre las filas visibles, pinta los fondos antes del primer plano, consulta `cell_is_selected_log` y `determine_colors`, agrupa atributos por corrida y omite fragmentos y caracteres invisibles. Combina marcas, usa `m_ringview.get_bidirow`, `log2vis` y `vis_get_shaped_char` para obtener orden y posición visual; `TextRequest` lleva carácter, columnas, posición y espejo. Reinterpretar UTF-8 fuera de esta ruta perdería información de celda y de dirección.
2. **Forma reutilizable (CPU).** `FontInfo::cache_ascii` precalienta los casos simples. `FontInfo::get_unistr_info` conserva `UnistrInfo` por fuente, con `m_ascii_unistr_info[128]` y la tabla `m_other_unistr_info`. En un fallo usa el layout Pango para medir y resolver glifos. La ruta GTK4 de `DrawingGsk::draw_text_internal` consulta `m_fonts[attr_to_style(attr)]`, elige la fuente efectiva incluido fallback, corrige ascent y bordes para el número de columnas y agrega la geometría Pango al lote `m_glyphs`. `flush_glyph_string` ajusta offsets y crea un `GskTextNode` con la fuente real, posiciones y RGBA. **No es una caché de píxeles de VTE.**
3. **Excepción de símbolos.** `Minifont::draw_graphic` puede dibujar gráficos locales directamente o consultar `cached_minifont_lookup` y reutilizar `CachedMinifont`. Su clave incluye carácter, dimensiones, escala y offsets. Para la vía con textura, `DrawingGsk::draw_surface_with_color_mask` combina máscara y color. No todos los caracteres especiales pasan por Pango ni todos pasan por una única textura. Los glifos de emoji con color propio tampoco equivalen a una máscara monocroma tintada.
4. **Raster y atlas (GTK, no VTE).** Para NGL, `gsk_gpu_node_processor_add_glyph_node` consulta `gsk_gpu_device_lookup_glyph_image`. La clave usa `PangoFont`, id del glifo, flags de posición subpíxel y escala, **no** el color del texto. Un acierto devuelve imagen, región y origen; un fallo reserva espacio con **1 px de padding** o crea otra imagen y encola `gsk_gpu_upload_glyph_op`. `gsk_gpu_upload_glyph_op_draw` usa `pango_cairo_show_glyph_string` para rasterizar; el backend sube el resultado y la GPU compone la máscara tintada o la imagen en color. No hay razón para descargar el atlas. Cairo no tiene este contrato de GPU. No se usaron símbolos privados de GTK en el parche.
5. **Orden y daño.** `Terminal::draw_cells` maneja atributos y decoraciones; `Terminal::draw` pinta fondo y filas, después preedición y `paint_cursor` (el cursor de bloque puede redibujar un carácter). Por eso el parche habilita el halo solo dentro de `draw_rows`, no sobre cualquier llamada a dibujo de texto. `DrawingGsk::clip` documenta que GTK4 construye el grafo y deja a GSK calcular diferencias; no hereda la optimización por rectángulos Cairo de GTK3. Un acierto de atlas ahorra fabricar la imagen, **no** garantiza coste proporcional solo a las celdas que cambiaron. Las imágenes de Nieves están fuera de esta ruta; Sixel no estaba habilitado y no se lo declara validado.

### Alternativas por relación esperada entre calidad, coste y mantenimiento

| Orden y alcance                                                           | Implementación y API                                                                                                                                                                                                           | CPU / GPU / memoria                                                                                                                                                                                                                                                                       | Evidencia y decisión                                                                                                                                                                                                                               |
| ------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1. Máscara de halo precalculada, tintada al dibujar                       | En VTE, a partir de fuente y glifos efectivos en `drawing-gsk.cc`, con apoyo en `fonts-pangocairo.*` y una vía explícita para `minifont.cc`. Texturas/máscaras públicas de GTK; caché propia limitada, no acceso al atlas GSK. | Un fallo rasterizaría localmente la máscara si VTE no la posee y la filtraría una vez; un acierto necesitaría componer un halo, idealmente en lotes. Conserva el dibujo nítido de GSK. Sin descargas.                                                                                     | **Media, no medida.** Mejor siguiente experimento para un radio fijo; no prometer una sola llamada GPU por corrida. Sin agrupamiento, un nodo/máscara por carácter puede ser peor que el prototipo. Mantener un parche VTE y la política de caché. |
| 2. Capa semántica por fila o corrida, blur separable o a media resolución | Extender `draw_rows`/`draw_cells` y `DrawingGsk` para emitir solo primer plano antes del texto normal. Operaciones públicas de snapshot, caché de filas con margen.                                                            | Reutiliza forma y color; invalidar fila y vecinos al cambiar tinta, selección, cursor o escala. Textura intermedia y mezcla; dos direcciones para un gaussiano separable.                                                                                                                 | **Media.** Cubre más tipos de tinta si se conectan explícitamente. Color y sangrado entre límites requieren pruebas. El scroll reasignaría filas; con salida densa puede invalidarse todo el viewport. No medida.                                  |
| 3. Muestras desplazadas de la geometría existente                         | Parche probado en `src/vte.cc`, `src/drawing-gsk.hh` y `src/drawing-gsk.cc`. Usa `gsk_text_node_new` y `GtkSnapshot` públicos dentro del renderizador de VTE.                                                                  | Un nodo auxiliar de tinta por lote elegible y cuatro apariciones desplazadas, además del original. Puede acertar en el atlas; sigue pagando emisión, procesamiento y mezcla. No son cuatro capturas ni necesariamente cuatro pasadas de framebuffer.                                      | **Alta como demostración, baja como producto.** Bajo mantenimiento relativo, no cumple coste ni cobertura. Medida abajo.                                                                                                                           |
| 4. Shader integrado en el backend del atlas                               | Coordinar semántica en VTE con una operación nueva de GTK/GSK y su implementación de backend. Una aplicación no puede crear un nuevo tipo público de render node con acceso al atlas privado.                                  | Un quad expandido podría muestrear 4–9 posiciones o una máscara precalculada; habría que acotar UV o ampliar padding para evitar leer glifos vecinos. Sin readback. SDF/MSDF exigiría generar y almacenar otra representación; no resuelve por sí solo emojis, hinting ni fallback Cairo. | **Baja para un fork local de dos bibliotecas**, interesante solo con colaboración upstream. Ni el coste del shader ni la equivalencia del fallback están medidos.                                                                                  |

Una composición externa o un shader del compositor no recibe la pertenencia semántica de los píxeles. Duplicar el layout con Pango o filtrar el snapshot de la parte 1 no soluciona eso. No se propone cambiar de emulador. Para radios pequeños conviene comparar suma alfa controlada, dilatación suave y blur separable; mezcla aditiva sin límite y halo de color único no conservan el aspecto pedido.

**Presupuesto de la alternativa 1 (estimación, no medición):** para 2.048 máscaras A8 de tinta de 12 × 20 px, con margen de 3 px en cada lado, el mínimo de texels es `2048 × 18 × 26 = 958464 bytes` (~0,91 MiB); RGBA8 cuadruplicaría ese valor. Faltan padding de atlas, metadatos, fragmentación y almacenamiento del driver. Usar LRU con límite en bytes y clave por fuente efectiva (incluye estilo/fallback), glifo, escala, subpíxel, radio y calidad. El RGB y la intensidad no forman parte de la clave monocroma. Un cambio de fuente/zoom/radio debe cambiar de generación, liberar bajo presión y no disparar precálculo de todo Unicode. Compartir recursos compatibles por dispositivo; no renderizar pestañas ocultas. La creación del halo puede escalar con los fallos de caché; el coste de composición continúa escalando con la tinta visible que haya que dibujar.

```mermaid
flowchart LR
	A[Celdas y BiDi] --> B[Filas y colores efectivos]
	B --> C[Fondos normales]
	B --> D[Glifos Pango o Minifont]
	D --> H[Máscara de halo en caché]
	C --> K[Componer halo tintado]
	H --> K
	K --> T[Texto original nítido]
	D --> T
	T --> U[Preedición y cursor normales]
```

El diagrama es una propuesta para la caché, **no** describe un atlas de halos ya implementado. El parche sí funciona en el dibujo de filas con fondo opaco: mezcla cuatro muestras axiales de 1 px lógico al 4 % del color de la corrida y luego dibuja el lote original. Aproxima un halo, no un gaussiano exacto. No crea una segunda instancia para el efecto, temporizador, proceso de shell, captura ni transferencia GPU→CPU. El banco sí crea pestañas independientes para medirlas. Seleccionar suspende el efecto entero, decisión conservadora del prototipo, no una preferencia estable.

### Medición en ventana presentada

Rama `experiment/vte076-glyph-glow`, worktree hermano `../nieves-glow-lab`. En `experiments/vte-glow/`: parche reproducible sobre el tarball, `bench.c`, `matrix.sh`, instrucciones, PNG, `results.csv` (72 procesos) y `off-control.csv` (6 controles). Sin instalación ni configuración de Nieves. La copia local del tema consultada tiene `window_opacity=90`; no se presupone que todas las instalaciones usen ese valor.

X11, GTK 4.14.5, VTE 0.76.0 compilado en release; Mesa Intel RPL-U, NGL y Cairo. Ventana 800 × 440; calentamiento 20 cuadros y 60 observaciones por proceso, tres procesos por condición, orden A/B invertido en la segunda repetición. Una línea coloreada por tick, 64 líneas por tick o scroll sobre historial precargado. Una pestaña a 11 pt y cuatro a 14 pt (tres ocultas y sin carga continua). No se pueden separar causalmente pestañas y fuente en esa pareja; las comparaciones de efecto sí mantienen ambos constantes. Medianas de los percentiles de tres procesos, tiempos de `before-paint` a `after-paint` en ms, no tiempo de GPU:

| Escenario                  | p50 sin / con | p95 sin / con | CPU de proceso sin / con, ms por muestra de 60 cuadros |
| -------------------------- | ------------: | ------------: | -----------------------------------------------------: |
| NGL, moderado, 1 pestaña   | 1,059 / 1,659 | 1,453 / 1,949 |                                           76,1 / 105,0 |
| NGL, denso, 1 pestaña      | 1,256 / 1,761 | 1,665 / 2,178 |                                           88,2 / 108,8 |
| NGL, scroll, 1 pestaña     | 0,366 / 0,567 | 0,497 / 0,717 |                                            35,9 / 46,0 |
| NGL, denso, 4 pestañas     | 1,090 / 1,513 | 1,440 / 1,960 |                                            75,3 / 96,6 |
| Cairo, moderado, 1 pestaña | 0,884 / 2,463 | 1,149 / 4,298 |                                           65,5 / 173,8 |
| Cairo, denso, 1 pestaña    | 0,965 / 2,233 | 1,332 / 2,729 |                                           70,6 / 146,6 |

Para NGL moderado, el p95 de pintura sube **34 %**, pero el p95 entre cuadros solo pasa de 17,69 a 18,14 ms. En denso sube **31 %** en pintura y el intervalo p95 pasa de 17,46 a 17,50 ms. La sincronización del display puede esconder un aumento de trabajo: no interpretar cadencia estable como coste cero. En denso NGL de una pestaña la mediana del máximo RSS es 109828 / 110116 KiB; no es una medición de memoria de atlas. Control NGL moderado: p95 mediano de 1,454 ms para el tarball intacto frente a 1,359 ms para el parche apagado. No demuestra una mejora ni equivalencia estadística; la ruta apagada no construye nodos de halo. Los contadores GPU, asignaciones, bytes transferidos, aciertos/fallos del atlas y pasadas físicas **no se instrumentaron**. Número de muestras de tinta no equivale a draw calls. El banco mide ventanas reales, no latencia tecla-a-fotón, y no garantiza que cada lote alimentado se presente en el mismo tick.

### Fidelidad, mantenimiento y siguiente decisión

- Las capturas NGL originales con/sin el parche sobre fondo opaco difieren en 6689 de 126324 píxeles; incluyen el mismo aviso de la compilación local sin GnuTLS. La pareja muestra negrita, ANSI, 256 colores, true color y fondo de celda. No es una métrica de calidad del halo. La escena serializada de la selección de prueba fue idéntica en ambas condiciones. No se modificaron datos de copia, fuentes ni geometría del texto original.
- No se ha certificado parpadeo/foco, copiado real, wallpaper animado, redimensionamiento interactivo, zoom en caliente, combinaciones complejas, caracteres dobles ni Sixel. Los símbolos de Minifont y los lotes con glifos en color quedan sin halo. El halo de una corrida puede solaparse con la tinta nítida de una corrida anterior: no equivale a una capa de halo globalmente ordenada. No activar en producción.
- La siguiente prueba recomendada es **una caché acotada para un alfabeto repetido**, primero en una fila con dos colores y pesos, y con fallos forzados por zoom. Comparar CPU, p95 y memoria contra la misma compilación sin parche, contar altas, reutilizaciones, expulsiones y bytes subidos; probar escala fraccionaria y texto multicolor adyacente. Abandonar si la gestión del caché o el número de nodos anulan la ganancia. Después extender por separado Minifont, fallback y glifos en color, con pruebas de orden y una compilación con Sixel. Ampliar el factorial: variar fuente y pestañas independientemente, probar actividad en segundo plano e inactividad sin ticks de prueba.
- Solo tras superar calidad y presupuestos: diseñar una propiedad opcional upstream en VTE (habilitación, intensidad, radio), desactivada por defecto, sin dependencia de GTK privado. En Nieves los futuros puntos serían `src/submodules/init.c`, `include/theme.h`, `src/theme.c` y `src/preferences.c`; **ninguno se modificó**. Un fork tendría que revalidar el parche, el orden de dibujo y los benchmarks en cada actualización, además de incorporar las correcciones de seguridad de VTE. No distribuir esta biblioteca de laboratorio como sustituto del paquete del sistema.
