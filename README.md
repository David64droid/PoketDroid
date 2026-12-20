# PoketDroid — emulador de PocketStation para Android

Núcleo propio en C (`core/`) que usa el **núcleo ARM7TDMI de mGBA** (MPL 2.0, `core/mgba-arm/`,
commit `d1ffd58`, sin modificar) y una app Android mínima (`android/`).
El BIOS **no** se incluye: usa tu `pocketstation.bin` (16 384 bytes).

## Estado

| Parte | Estado |
|---|---|
| CPU ARM/Thumb, bus de memoria, RAM/BIOS/Flash, banking de flash virtual | Probado en PC (`core/test/test_core.c`, con ASan/UBSan) |
| Arranque del BIOS real (C110) | Probado en PC: muestra "Hello", responde a los botones y llega al GUI de fecha/hora |
| Interrupciones IRQ/FIQ, timers, CLK_STOP, LCD 32x32, botones, RTC, DAC | Implementado; IRQ de Timer0 y reposo/despertar probados |
| DOOM (`doom.mcd`) | Probado en PC: arranca, muestra el título y se juega, con el botón **Timers: rápidos** (ver abajo) |
| Escritura de flash (desbloqueo AA/55/A0) y tarjeta nueva a partir de un ejecutable "SC" | Implementado, **sin probar con el BIOS real** |
| App Android (JNI, pantalla, cruceta, FIRE, audio) | **Sin compilar ni probar**: aquí no hay Android SDK |
| Puerto COM (PSX) e infrarrojos | No emulados (devuelven 0) |

Todo lo que la documentación marca como desconocido está comentado como `[GUESS]` en `core/ps_core.c`
(polaridad del bit 4 de CLK_MODE, modos de filas del LCD, timers, estados de espera del BIOS…).
El BIOS real es el que dirá cuáles hay que corregir.

## Compilar el APK sin PC (GitHub Actions)

1. Sube esta carpeta a un repositorio nuevo de GitHub.
2. Pestaña **Actions** → "Compilar APK" (se ejecuta sola con cada push).
3. Cuando termine, descarga el artefacto **PoketDroid-debug** (un zip con el `.apk`) e instálalo.

El flujo primero ejecuta la prueba del núcleo y después compila. Si falla, el log dirá dónde.
En PC también sirve abrir `android/` con Android Studio.

## Uso

1. **BIOS** → elige `pocketstation.bin`.
2. **Juego** → elige una tarjeta (`.mcr`/`.bin` de 128 KB, `.gme`, `.vmp`) o un ejecutable PocketStation `.bin` ("SC").
3. Cruceta + FIRE táctiles. La tarjeta y la RAM se guardan al salir de la app.

## Licencias

`core/mgba-arm/` es de mGBA (Jeffrey Pfau y colaboradores), MPL 2.0 (`LICENSE-MPL-2.0`). Se conservan sus
avisos y no se modificó ningún archivo. El mapa de hardware sale de psx-spx (nocash).

## Timers rápidos (compatibilidad con DOOM)

Con el modelo de la documentación (T0 = reloj de CPU ÷512, que es lo que usa el BIOS a 30 Hz), DOOM
tardaría ~8 s por frame: programa Timer0 con 62500 y hereda el divisor del BIOS. El botón
**Timers: rápidos** divide por 2 en lugar de 512, **solo mientras corre código de la tarjeta**; el BIOS no se ve
afectado. No sé si el hardware real hace algo distinto; es una compatibilidad empírica, activada por defecto.
Otros juegos que programen sus propios timers pueden necesitar **Timers: fieles**.

`IOP_DATA` bit 4 se reporta como 0 (sin acoplar): DOOM lo usa para rotar la pantalla.

## Cómo lanzar un juego desde el GUI del BIOS

Probado en el emulador con `doom.mcd`: en la pantalla de fecha/hora pulsa **Abajo**, luego **FIRE**,
**Derecha** (o Izquierda) y **FIRE**. Antes de eso, el BIOS pide una vez pulsar FIRE varias veces tras "Hello".

## Robustez (qué se corrigió y cómo se comprueba)

- **Reloj (RTC):** los eventos de la CPU avanzan por *tiempo* (~30 µs), no por ciclos; con la CPU lenta la señal
  de 4096 Hz se muestreaba mal. `RTC_ADJUST` suma una vez por flanco (el BIOS escribe dos veces por vuelta).
- **`F_CTRL`** lee el bit 0 en 1; el BIOS lo espera y se colgaba al salir de la pantalla de fecha.
- Cada frame tiene una guarda: aunque el código emulado se cuelgue, la app no se bloquea.
- El BIOS se valida (`C…` en 1DFCh y `J…` en 3FFCh) para no ejecutar un archivo equivocado.
- **Reset**: toque normal = reinicio (conserva RAM); **mantener pulsado** = reset total (borra RAM y reloj).
- `core/test/fuzz_bios.c` ejecuta miles de escenarios aleatorios con tu BIOS y detecta cuelgues.
  Antes de los arreglos fallaban casi todos los escenarios en caliente; ahora 0 en más de 1000.

## Botones (por qué FIRE solo funcionaba a veces)

`INT_LATCH` ya no refleja los botones mientras están pulsados (solo se latchea el flanco si el software
habilitó la IRQ de ese botón). Con el espejo anterior, el callback de IRQ del BIOS veía el bit 0..4 puesto, salía
por una rama temprana y no atendía el Timer0: el GUI solo reaccionaba a una pulsación en instantes sueltos
y el icono de DOOM no arrancaba al pulsar FIRE. Ahora un solo FIRE lanza el juego (probado barriendo el instante de la pulsación).
