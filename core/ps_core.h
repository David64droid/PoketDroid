/* PoketDroid - núcleo de emulación de Sony PocketStation.
 * Usa el núcleo ARM7TDMI de mGBA (MPL 2.0) en core/mgba-arm/.
 * Mapa de memoria y registros según psx-spx (nocash). */
#ifndef PS_CORE_H
#define PS_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PS PS;

/* Botones: mismos bits que INT_INPUT (0A000004h). */
enum {
	PS_BTN_FIRE = 1 << 0,
	PS_BTN_RIGHT = 1 << 1,
	PS_BTN_LEFT = 1 << 2,
	PS_BTN_DOWN = 1 << 3,
	PS_BTN_UP = 1 << 4,
};

#define PS_BIOS_SIZE 0x4000
#define PS_FLASH_SIZE 0x20000
#define PS_RAM_SIZE 0x800
#define PS_LCD_W 32
#define PS_LCD_H 32
#define PS_AUDIO_RATE 48000
#define PS_FPS 60
#define PS_AUDIO_PER_FRAME (PS_AUDIO_RATE / PS_FPS)

PS* ps_create(void);
void ps_destroy(PS* ps);

/* Devuelve 0 si todo va bien. */
int ps_load_bios(PS* ps, const uint8_t* data, size_t len);
/* Acepta imagen de memory card (128 KB, .mcr/.bin), .gme (cabecera 3904 B),
 * .vmp (cabecera 128 B) o un ejecutable PocketStation "SC" suelto, que se
 * envuelve en una tarjeta nueva con un directorio mínimo. */
int ps_load_card(PS* ps, const uint8_t* data, size_t len);

void ps_reset(PS* ps);
/* Reset total: borra la RAM respaldada por batería y el RTC. */
void ps_cold_reset(PS* ps);
void ps_set_buttons(PS* ps, uint8_t mask);
/* Compatibilidad con DOOM: Timer0 ~240x más rápido mientras corre código de la tarjeta. */
void ps_set_fast_timers(PS* ps, int on);

/* Ejecuta ~1/60 s de tiempo emulado. */
void ps_run_frame(PS* ps);

/* 1024 píxeles (32x32); 'on' = píxel negro, 'off' = píxel blanco. */
void ps_get_pixels(const PS* ps, uint32_t* out, uint32_t on, uint32_t off);
/* Audio mono s16 del último frame; devuelve nº de muestras (800). */
int ps_get_audio(const PS* ps, int16_t* out, int max);

/* Persistencia: memoria flash (tarjeta) y RAM respaldada por batería. */
uint8_t* ps_flash(PS* ps);
uint8_t* ps_ram(PS* ps);

/* Depuración. */
uint32_t ps_debug_read32(PS* ps, uint32_t addr);
uint32_t ps_debug_pc(const PS* ps);
uint32_t ps_debug_reg(const PS* ps, int n);
extern void (*ps_debug_hook)(PS*); /* se llama en cada evento (~128 ciclos) */
uint32_t ps_debug_halted(const PS* ps);
void ps_debug_step(PS* ps); /* ejecuta una instrucción */
void ps_debug_jump(PS* ps, uint32_t addr);
void ps_debug_write32(PS* ps, uint32_t addr, uint32_t v);

#ifdef __cplusplus
}
#endif
#endif
