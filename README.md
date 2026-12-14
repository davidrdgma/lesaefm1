# EASEL FM1 · prototipo de audio (simulador, sin dispositivo)

Oscilador senoidal en `core/` (C99 puro) conectado a una copia modificada del template de fm1-base.
- Teclas físicas y MIDI entrante tocan su nota (temperada, A4 = 440 Hz), monofónico con prioridad a la última nota:
  al soltarla vuelve la anterior que siga mantenida. Teclado y MIDI comparten la misma pila de notas.
- PLAY mantenido (0,6 s) = bordón (latch), independiente del teclado; suena a la última nota tocada (al inicio, A3 =
  220 Hz). PLAY corto = reproducir / detener el patrón.
- Pattern Sequencer (fase 2, `core/easel_pattern.[ch]`): REC → tocar → PLAY. REC corto graba (LIVE o STEP según K1 de
  la página PATTERN, tercera del módulo SEQ), REC mantenido borra el patrón (pregunta: REC otra vez). Durante una toma,
  REC la termina y PLAY la termina y reproduce. Hasta 64 pasos y 64 notas; se guarda con SAVE (con el patrón parado).
- K1/K2 siguen girando (valores guardados, 24..96 y ±50) pero ya no controlan la frecuencia. MASTER = volumen.
No se ha compilado para el FM-1 ni flasheado nada.

## Requisitos (WSL2 Ubuntu 24.04, o Linux)
    sudo apt update && sudo apt install -y build-essential python3 python3-pil git
    git clone --recursive https://github.com/charlesvestal/fm1-base ~/fm1-base     # commit auditado: c191340 (bsp 34a15b9)

## Ejecutar
    cd easel-fm1-proto            # en el sistema de archivos de WSL (~/), no en /mnt/c: es mucho más rápido
    FM1_BASE=~/fm1-base sh tools/run_proto.sh

Salida esperada: tests del núcleo `ok`, `easel_basic: checks ok: 16`, `easel_keys: checks ok: 67` y diez líneas `ok` de WAV.
Los WAV quedan en `app/build/host/` (44,1 kHz, 16 bits, estéreo). Para oírlos desde Windows:
`explorer.exe app/build/host` y abre `a440.wav`.

## Qué hay
- `core/easel_osc.[ch]` oscilador senoidal; `core/easel_pitch.[ch]` nota MIDI → Hz; `core/easel_notes.[ch]` pila de notas
  last-note priority. Tests en `core/tests/` (libm solo como referencia).
- `app/` copia del template de fm1-base con los cambios de `docs/app.c.diff`; `app/fm1.toml` añade
  `o2 = [...]` con las tres unidades del core e `include = ["../core"]`.
- `app/tests/easel_basic.txt` (arranque, PLAY, K1/K2) y `app/tests/easel_keys.txt` (teclado, MIDI, octava): scripts del simulador; `tools/analyse_wav.py` mide la frecuencia del WAV.
