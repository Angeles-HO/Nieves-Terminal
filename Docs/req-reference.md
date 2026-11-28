# Referencia de req

## Peticiones y archivos REST

`req [-s] MÉTODO URL [-H CABECERA] [-d CUERPO]` envía una petición directa. `-H` puede repetirse. En este modo, `-s` solo se admite antes del método y no suprime los metadatos de respuesta.

`req -r ARCHIVO` o `req -r ARCHIVO --list` lista las peticiones sin enviarlas. `--all` las ejecuta en orden y se detiene ante un error o un estado HTTP de 400 o superior; `--request NOMBRE` ejecuta solo la petición nombrada, sin ejecutar sus dependencias.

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

## Editor

En la ventana de Nieves, `req -e [ARCHIVO]` abre el editor gráfico: `Ctrl+Enter`, el margen o el enlace sobre cada petición la envían; `Ctrl+Shift+Enter` ejecuta todas y `Esc` cancela el envío. El editor pide confirmación antes de ejecutar todas si alguna usa un método distinto de GET o HEAD. Fuera de la ventana se usa `$EDITOR` o `nano`; sin archivo, se crea uno temporal y se muestra su ruta.

El panel ofrece un historial de respuestas de la sesión y permite guardar el cuerpo recibido, también si es binario. El archivo guardado contiene los bytes originales, sin ocultar secretos. Los colores del editor y del panel pueden configurarse en la pestaña **REST** de Preferencias o mediante las claves `req_*_color` de `theme.conf` y los perfiles. Una clave vacía usa el valor predeterminado del tema.

## Historial y seguridad

`req -l [-n N]` o `req --history [-n N]` lista el historial persistente: muestra 20 entradas por defecto y admite `N` entre 1 y 200. `req -l ID` muestra una petición y sus metadatos; `req -l ID -s` pide confirmación y la reenvía si no contiene valores ocultados. `req -l --clear` pide confirmación y borra el historial. `--history` admite las mismas opciones que `-l`; `ID` puede ser un prefijo inequívoco de al menos ocho caracteres.

El historial está activado por defecto y se puede desactivar con `req_history=false` en el perfil o en Preferencias. Se guarda con permisos `0600` en `$XDG_STATE_HOME/nieves-terminal/req-history`, o en `~/.local/state/nieves-terminal/req-history`. Agrupa peticiones idénticas y conserva hasta 200. El panel permite insertar entradas del archivo actual sin enviarlas. Al reenviar una entrada de archivo se vuelven a leer sus variables actuales; las dependencias de respuestas anteriores no se ejecutan automáticamente.

En peticiones directas se ocultan cabeceras y campos de nombre sensible; los cuerpos de formato desconocido se ocultan por completo. Una entrada con valores ocultos no se puede reenviar. El filtrado no identifica todos los secretos posibles, y las peticiones de archivos y del editor se guardan tal como están escritas, sin resolver variables: no incluyas credenciales literales en ellas. Los identificadores son hashes de la petición original, incluidos los valores ocultados.

La respuesta se limita a 2 MB. La CLI muestra el cuerpo de texto sin ocultar secretos, y `--list` muestra las URL del archivo. El panel gráfico intenta ocultar valores conocidos de `.env` y `$processEnv`, pero no detecta todas sus transformaciones ni los secretos escritos directamente: revisa las salidas antes de compartirlas. La shell guarda además los comandos literales en su propio historial: evita escribir credenciales directamente en la línea de comandos.

El cuerpo de la CLI va a la salida estándar y el estado a la salida de errores, por lo que `req GET URL | jq .` puede procesar JSON. El color solo se emite en una terminal y se desactiva cuando está definida `NO_COLOR`, incluso si está vacía. Sin color también se eliminan del cuerpo las secuencias de escape recibidas del servidor.
