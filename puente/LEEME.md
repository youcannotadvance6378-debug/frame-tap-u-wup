# Puente para PC (video, audio y botones)

Frame Tap U tiene dos formas de uso:

| | Modo directo | Modo puente |
|---|---|---|
| Qué abres en el GamePad | la app Frame Tap U WUP | **Stream** (botón **-** en el Homebrew Menu) |
| PC | no hace falta | encendido y ejecutando `puente.py` |
| Audio y botones | sí | sí |
| Video | no | sí |

En modo directo el GamePad sirve como mando de reemplazo y altavoz a distancia.

> **Latencia:** el modo puente añade retraso (recibir, decodificar, volver a codificar y reenviar). Ese retraso extra viene del puente y de la red, no del GamePad. Conecta el PC por **Ethernet** (recomendado) o por **Wi-Fi 6**.

> **Estado: experimental.** Probado solo con una Switch y un GamePad simulados.

## Instalación

1. En GitHub: pestaña **Actions** → **Build PC bridge** → la ejecución más reciente → descarga `puente-windows` o `puente-linux` y descomprímelo.
2. Instala Python 3 y ffmpeg.
   - Windows: `winget install Python.Python.3.12` y `winget install Gyan.FFmpeg`
   - Linux (Debian/Ubuntu): `sudo apt install python3 ffmpeg`

## Uso

1. Switch: **Connection: Network** (reinicia), **Game audio** y **Controls from the viewer** activados.
2. GamePad: pulsa **-** en el Homebrew Menu hasta ver "Ready to Connect".
3. PC, dentro de la carpeta descomprimida: `python puente.py 192.168.1.50` (la IP de tu Switch). En Linux: `python3 puente.py ...`

Si Windows pregunta por el firewall, permite Python en redes privadas. Si el GamePad no se encuentra, añade `--gamepad SU_IP`.

El botón **TV** es el HOME de la Switch. **HOME** abre el menú del GamePad (Resume / Disconnect).
