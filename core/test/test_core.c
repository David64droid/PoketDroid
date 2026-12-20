/* Prueba de humo del núcleo: ejecuta un "BIOS" mínimo escrito a mano en ARM. */
#include <stdio.h>
#include <string.h>
#include "../ps_core.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FALLO: %s\n", msg); fails++; } else printf("ok: %s\n", msg); } while (0)

/* Segundo programa: IRQ de Timer0 + dormir con CLK_STOP y despertar. */
static int test_irq(void) {
	static uint8_t bios[PS_BIOS_SIZE];
	uint32_t* w = (uint32_t*) bios;
	w[0] = 0xE3A00404; w[1] = 0xE2800010; w[2] = 0xE1A0F000; w[3] = 0xE1A00000;
	uint32_t prog[] = {
		0xE3A00406, 0xE3A01003, 0xE5801000,        /* F_CTRL=3: RAM en 0 */
		0xE59F107C, 0xE3A00018, 0xE5801000,        /* RAM[18h] = ldr pc,[pc,#18h] */
		0xE59F1074, 0xE3A00038, 0xE5801000,        /* RAM[38h] = 04000100h        */
		0xE3A0040A, 0xE3A01080, 0xE5801008,        /* INT_MASK_SET = bit7 (T0)    */
		0xE2800880, 0xE3A01064, 0xE5801000,        /* T0_RELOAD = 100             */
		0xE3A01004, 0xE5801008,                    /* T0_MODE = enable            */
		0xE10F0000, 0xE3C00080, 0xE121F000,        /* habilitar IRQ en CPSR       */
		0xE3A0040B, 0xE3A01001, 0xE5801004,        /* CLK_STOP = 1 (dormir)       */
		0xEAFFFFFE,
	};
	memcpy(bios + 0x10, prog, sizeof(prog));
	w[0xA0 / 4] = 0xE59FF018;
	w[0xA4 / 4] = 0x04000100;
	uint32_t handler[] = {
		0xE3A02C02, 0xE5923000, 0xE2833001, 0xE5823000, /* RAM[200h]++ */
		0xE3A0440A, 0xE3A05080, 0xE5845010,            /* INT_ACK = bit7 */
		0xE25EF004,                                    /* subs pc,lr,#4 */
	};
	memcpy(bios + 0x100, handler, sizeof(handler));
	bios[0x1DFC] = 'C'; bios[0x3FFC] = 'J';
	PS* ps = ps_create();
	ps_load_bios(ps, bios, sizeof(bios));
	for (int i = 0; i < 3; ++i) ps_run_frame(ps);
	uint32_t n = ps_debug_read32(ps, 0x200);
	printf("IRQs atendidas en 3 frames: %u\n", n);
	int ok = n > 100;
	CHECK(ok, "IRQ de Timer0 se entrega, el handler vuelve y la CPU despierta de CLK_STOP");
	ps_destroy(ps);
	return ok;
}

/* Regresión: con la CPU a la velocidad mínima y el RTC en pausa (4096 Hz), INT_INPUT.9 debe
 * oscilar. Con pasos de eventos fijos en ciclos se muestreaba con aliasing y parecía fija en 0,
 * y el BIOS real se quedaba esperando para siempre al ajustar la hora. */
static int test_rtc_lenta(void) {
	static uint8_t bios[PS_BIOS_SIZE];
	uint32_t* w = (uint32_t*) bios;
	w[0] = 0xE3A00404; w[1] = 0xE2800010; w[2] = 0xE1A0F000; w[3] = 0xE1A00000; /* salto a 04000010h */
	uint32_t p[32]; int n = 0;
	p[n++] = 0xE3A0040B;             /* mov r0,#0x0B000000       */
	p[n++] = 0xE3A01001;             /* mov r1,#1                */
	p[n++] = 0xE5801000;             /* str r1,[r0]  CLK_MODE=1 (63 kHz) */
	p[n++] = 0xE2800880;             /* add r0,r0,#0x800000      */
	p[n++] = 0xE5801000;             /* str r1,[r0]  RTC_MODE=1 (pausa, 4096 Hz) */
	p[n++] = 0xE3A0040A;             /* mov r0,#0x0A000000       */
	p[n++] = 0xE3A02000;             /* mov r2,#0   (contador)   */
	p[n++] = 0xE3A03000;             /* mov r3,#0   (anterior)   */
	p[n++] = 0xE3A0640D;             /* mov r6,#0x0D000000       */
	p[n++] = 0xE2866C01;             /* add r6,r6,#0x100         */
	int loop = n;
	p[n++] = 0xE5904004;             /* loop: ldr r4,[r0,#4]     */
	p[n++] = 0xE2044C02;             /* and r4,r4,#0x200         */
	p[n++] = 0xE1540003;             /* cmp r4,r3                */
	int beq = n; p[n++] = 0;         /* beq loop                 */
	p[n++] = 0xE1A03004;             /* mov r3,r4                */
	p[n++] = 0xE2822001;             /* add r2,r2,#1             */
	p[n++] = 0xE5862000;             /* str r2,[r6]  VRAM[0]=cuenta */
	int bl = n; p[n++] = 0;          /* b loop                   */
	uint32_t base = 0x10;
	p[beq] = 0x0A000000 | (((int32_t) ((loop * 4 + base) - (beq * 4 + base + 8)) >> 2) & 0xFFFFFF);
	p[bl] = 0xEA000000 | (((int32_t) ((loop * 4 + base) - (bl * 4 + base + 8)) >> 2) & 0xFFFFFF);
	memcpy(bios + 0x10, p, n * 4);
	bios[0x1DFC] = 'C'; bios[0x3FFC] = 'J';
	PS* ps = ps_create();
	ps_load_bios(ps, bios, sizeof(bios));
	for (int i = 0; i < 3; ++i) ps_run_frame(ps);
	uint32_t cuenta = ps_debug_read32(ps, 0x0D000100);
	printf("transiciones de INT_INPUT.9 con CPU a 63 kHz en 3 frames: %u\n", cuenta);
	int ok = cuenta > 1000; /* antes del arreglo: ~290 */
	CHECK(ok, "RTC en pausa oscila a 4096 Hz incluso con la CPU lenta (sin aliasing)");
	ps_destroy(ps);
	return ok;
}

/* Regresión: los botones no deben aparecer en INT_LATCH mientras se mantienen pulsados si su
 * interrupción no está habilitada. El callback de IRQ del BIOS sale por una rama temprana si ve
 * esos bits y entonces no atiende el Timer0: el GUI solo reaccionaba a FIRE en instantes sueltos. */
static int test_botones_latch(void) {
	PS* ps = ps_create();
	ps_set_buttons(ps, PS_BTN_FIRE);
	int a = (ps_debug_read32(ps, 0x0A000000) & 1) == 0;
	int in = (ps_debug_read32(ps, 0x0A000004) & 1) == 1;
	CHECK(a, "FIRE pulsado no aparece en INT_LATCH si su IRQ esta deshabilitada");
	CHECK(in, "FIRE pulsado si aparece en INT_INPUT (nivel)");
	ps_set_buttons(ps, 0);
	ps_debug_write32(ps, 0x0A000008, 1); /* INT_MASK_SET = bit0 */
	ps_set_buttons(ps, PS_BTN_FIRE);
	int b = (ps_debug_read32(ps, 0x0A000000) & 1) == 1;
	CHECK(b, "con la IRQ del boton habilitada, la pulsacion queda latcheada");
	ps_destroy(ps);
	return a && in && b;
}

int main(void) {
	static uint32_t code[] = {
		/* trampolin: como el BIOS real, salta a 04000000h antes de tocar F_CTRL */
		0xE3A00404, /* mov r0,#0x04000000          */
		0xE2800010, /* add r0,r0,#0x10             */
		0xE1A0F000, /* mov pc,r0   -> 04000010h    */
		0xE1A00000, /* nop                         */
		0xE3A0040D, /* mov r0,#0x0D000000          */
		0xE2800C01, /* add r0,r0,#0x100            */
		0xE3E01000, /* mvn r1,#0                   */
		0xE5801000, /* str r1,[r0]    VRAM[0]=-1   */
		0xE5801004, /* str r1,[r0,#4] VRAM[1]=-1   */
		0xE3A0040D, /* mov r0,#0x0D000000          */
		0xE3A01040, /* mov r1,#0x40   LCD activo   */
		0xE5801000, /* str r1,[r0]                 */
		0xE3A0040A, /* mov r0,#0x0A000000          */
		0xE2800880, /* add r0,r0,#0x800000 (T0)    */
		0xE3A01064, /* mov r1,#100                 */
		0xE5801000, /* str r1,[r0]    T0_RELOAD    */
		0xE3A01004, /* mov r1,#4      enable /2    */
		0xE5801008, /* str r1,[r0,#8] T0_MODE      */
		/* modo RAM + escritura/lectura en RAM */
		0xE3A0040C, /* mov r0,#0x0C000000 (-> luego 06000000) */
		0xE3A00406, /* mov r0,#0x06000000          */
		0xE3A01003, /* mov r1,#3                   */
		0xE5801000, /* str r1,[r0]  F_CTRL=3 (RAM en 0) */
		0xE3A00C01, /* mov r0,#0x100               */
		0xE3A010AB, /* mov r1,#0xAB                */
		0xE5801000, /* str r1,[r0]  RAM[0x100]=0xAB*/
		0xEAFFFFFE, /* b .                         */
	};
	static uint8_t bios[PS_BIOS_SIZE];
	memcpy(bios, code, sizeof(code));
	bios[0x1DFC] = 'C'; bios[0x3FFC] = 'J'; /* firmas de BIOS válido */
	PS* ps = ps_create();
	CHECK(ps_load_bios(ps, bios, sizeof(bios)) == 0, "cargar BIOS de prueba");
	ps_run_frame(ps);
	ps_run_frame(ps);
	CHECK(ps_debug_read32(ps, 0x0D000100) == 0xFFFFFFFF, "VRAM fila 0 escrita");
	CHECK(ps_debug_read32(ps, 0x0D000104) == 0xFFFFFFFF, "VRAM fila 1 escrita");
	CHECK((ps_debug_read32(ps, 0x0D000000) & 0x40) != 0, "LCD activo");
	CHECK((ps_debug_read32(ps, 0x0A000000) >> 7) & 1, "Timer0 genero peticion (INT_LATCH bit7)");
	CHECK(ps_debug_read32(ps, 0x00000100) == 0xAB, "F_CTRL=3 pasa a RAM y se escribe en RAM");
	CHECK((ps_debug_pc(ps) >> 24) == 4, "PC sigue en el bucle final dentro de la BIOS (04xxxxxxh)");

	uint32_t px[1024];
	ps_get_pixels(ps, px, 1, 0);
	CHECK(px[0] == 1 && px[31] == 1 && px[32] == 1 && px[64] == 0, "pixeles: 2 filas negras, resto blanco");

	/* Tarjeta: envolver un ejecutable "SC" y comprobar el directorio */
	static uint8_t exe[0x2000 + 100];
	memset(exe, 0, sizeof(exe)); exe[0] = 'S'; exe[1] = 'C';
	CHECK(ps_load_card(ps, exe, sizeof(exe)) == 0, "envolver ejecutable SC en tarjeta");
	uint8_t* f = ps_flash(ps);
	CHECK(f[0] == 'M' && f[1] == 'C', "cabecera MC");
	CHECK(f[128] == 0x51 && f[256] == 0x53, "directorio: bloque inicial 0x51 y final 0x53");
	CHECK(f[128 + 10 + 6] == 'P', "7o byte del nombre = 'P'");
	CHECK(f[0x2000] == 'S' && f[0x2001] == 'C', "ejecutable copiado al bloque 1");

	ps_destroy(ps);
	test_irq();
	test_rtc_lenta();
	test_botones_latch();
	printf(fails ? "\n%d FALLOS\n" : "\nTODO OK\n", fails);
	return fails != 0;
}
