/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal */
/* The template: the smallest complete fm1-base firmware. Copy this directory to start a firmware.
 * This header is the app's half of the contract with the platform (device/unity.c, host/plat_host.c). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "LESAEFM1"               /* (task 09) the splash, crash and safe-mode screens, the companion */
#define APP_SPLASH_RGB RGB(242, 120, 72)
#define APP_BLOCK 256u                   /* frames per audio block: 5.8 ms at 44.1 kHz */
#define APP_CANVAS_PX (240u * 120u)      /* the UI's largest strip, K1..K4's sliders: 57,600 B of the pool (default 69,120) */
#define APP_TOUCH                        /* velocity and pressure from the keys (lib/touch.h) */
#define APP_BTDEV                        /* Bluetooth MIDI devices (lib/btdev.h) */
#define APP_BLE_AT_BOOT (!template_ble_off())   /* Bluetooth at power-on: as the player left it (REC held) */
int template_ble_off(void);

/* the store: the app's objects, the panel calibration (the platform's) and Bluetooth's address and pairing among
 * them, and their flash offsets */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_BLE, OBJ_PSTATE, OBJ_BANK0, OBJ_BANK1, OBJ_BANK2, OBJ_BANK3, OBJ_BANK4, OBJ_PATTERN,
       OBJ_PBANK0, OBJ_PBANK1, OBJ_PBANK2, OBJ_PBANK3, OBJ_PBANK4, OBJ_PBANK5, OBJ_PBANK6, OBJ_PBANK7, OBJ_NOBJ };
/* the presets (app.c): OBJ_PSTATE the preset in use at the last SAVE (and its edits), OBJ_BANK0..4 the 64 user presets,
 * 13 a bank. Each an A/B pair of 4 KiB sectors (device/storage.c: CRC, torn-write safe), just under the panel's
 * calibration, in the data area's free part (0x97000..0xDBFFF: nothing else of the platform's or the app's there;
 * the numbers of the first three objects unchanged). OBJ_PATTERN: the pattern sequencer's pattern in use (app.c
 * ptn_save), below the presets, in the same free part. OBJ_PBANK0..7 (task 08): the pattern bank, 64 patterns, 8 a bank
 * (core/easel_pbank), just below it (0xBE000..0xCDFFF; the objects before keep their numbers) */
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u, 0xD0000u, 0xD2000u, 0xD4000u, 0xD6000u, 0xD8000u, 0xDA000u, 0xCE000u, \
                       0xBE000u, 0xC0000u, 0xC2000u, 0xC4000u, 0xC6000u, 0xC8000u, 0xCA000u, 0xCC000u}

/* the objects a computer may keep as files (fm1.toml companion = true: web/companion, tools/fm1_companion.py): object,
 * kind, what it may do, the file's name. Never OBJ_PANEL (the unit's own) or OBJ_BLE (this FM-1's pairings) */
#define APP_FILE_OBJS {{OBJ_SETTINGS, PLAT_FK_SETTINGS, PLAT_FF_READ | PLAT_FF_WRITE, "settings"}}
int app_file_busy(void);                 /* 1: no file written now (the pattern playing or recording) */
void app_file_changed(uint32_t obj);     /* the computer wrote obj: load it again */

/* the contract: the platform calls these */
void app_init(void);                     /* boot: the engine, then the saved settings (or defaults) */
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);   /* audio interrupt: n stereo frames, 24-bit */
void app_panic(void);                    /* silence now (before an update rewrites the flash) */
void app_ui_init(void);                  /* the first screen, after the splash */
void app_frame(void);                    /* the UI: input and a redraw, about 60 times a second */
void app_input_only(void);               /* between frames: input only */
void app_say(const char *a, const char *b);   /* a short message on the screen and to a screen reader */

/* the host simulator's checks (host/plat_host.c "expect"): octave, wave, note (-1 none), dirty, turnsN */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
#define APP_HOST_CMD                     /* the presets' tests: damage a stored bank, record or state (app.c) */
int app_host_cmd(const char *cmd, const char *a, const char *b, const char *c, const char *d);
#define APP_HOST_REBOOT                  /* a simulated power-on: the app's RAM as at power-on */
void app_host_reboot(void);
