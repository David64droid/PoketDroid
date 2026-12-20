/* PoketDroid - núcleo PocketStation. Referencia de hardware: psx-spx (nocash),
 * capítulo "Pocketstation". Todo lo marcado [GUESS] es una suposición porque
 * la documentación dice "unknown"; se ajusta contra el BIOS real. */
#include "ps_core.h"
#ifdef PS_TRACE
#include <stdio.h>
#endif

#include <stdlib.h>
#include <string.h>

#include <mgba/internal/arm/arm.h>
#include <mgba/internal/arm/isa-inlines.h>

void ARMRaiseFIQ(struct ARMCore* cpu); /* ps_arm_extra.c */

/* Bits de INT_INPUT / INT_LATCH / INT_MASK */
#define INT_BTN_MASK 0x001F
#define INT_COM (1u << 6)
#define INT_T0 (1u << 7)
#define INT_T1 (1u << 8)
#define INT_RTC (1u << 9)
#define INT_T2 (1u << 13)
#define INT_FIQ_MASK (INT_COM | INT_T2)

#define MAX_AUDIO_EVENTS 16384
#define QUANTUM 128

struct AudioEvent {
	int32_t cycle;
	int16_t level;
};

struct PS {
	struct mCPUComponent master; /* debe ser el primer campo: (PS*) cpu->master == ps */
	struct ARMCore cpu;

	uint8_t bios[PS_BIOS_SIZE];
	uint8_t ram[PS_RAM_SIZE];
	uint8_t flash[PS_FLASH_SIZE]; /* físico (08000000h) */
	uint8_t virt[PS_FLASH_SIZE]; /* vista virtual (02000000h), se reconstruye */
	uint16_t virtValid; /* bancos virtuales válidos (16 bancos de 8 KB) */
	uint8_t extra[256]; /* flash extra (06000300h): F_SN, F_CAL */
	uint8_t zero[8];

	int romAtZero;
	int biosLoaded;
	int fastTimers; /* compat DOOM, ver advance_peripherals */
	int inGame; /* el PC está en código de juego (02xxxxxxh) */

	/* Controladores de flash */
	uint32_t fCtrl, fStat, fWait1, fWait2;
	uint32_t fBankFlg;
	uint32_t fBankVal[16];
	int flashSeq; /* 0..2 = secuencia de desbloqueo, 3 = armada */

	/* Interrupciones */
	uint32_t latch, mask;
	uint32_t buttons;
	uint32_t rtcLevel;

	/* Timers */
	uint32_t tReload[3], tCount[3], tMode[3];
	uint32_t tAcc[3];

	/* Reloj / RTC */
	uint32_t clkMode;
	uint32_t clkToggle;
	uint64_t rtcNs;
	int rtcPaused;
	uint32_t rtcMode;
	int rtcSec, rtcMin, rtcHour, rtcDow, rtcDay, rtcMon, rtcYear;
	uint64_t rtcIrqNs;
	int rtcAdjReady; /* RTC_ADJUST solo cuenta una vez por flanco de la señal del RTC */

	/* LCD / audio */
	uint32_t lcdMode, lcdCal;
	uint8_t vram[128];
	uint32_t dacCtrl;
	int soundOn;
	int16_t dacLevel;
	struct AudioEvent events[MAX_AUDIO_EVENTS];
	int nevents;
	int16_t audio[PS_AUDIO_PER_FRAME];

	/* IOP */
	uint32_t iopCtrl, iopStop, battCtrl;

	/* Temporización */
	int32_t lastCycles;
	int32_t frameStart, frameTarget;
};

/* ------------------------------------------------------------------ */
/* Utilidades                                                         */
/* ------------------------------------------------------------------ */

static uint32_t clock_hz(uint32_t mode) {
	static const uint32_t hz[9] = {7995392, 63488, 126976, 253952, 507904, 1015808, 1998848, 3997696, 7995392};
	uint32_t r = mode & 0xF;
	if (r == 0) {
		r = 7; /* "00h = cuelga el hardware" -> no usar */
	}
	return r > 8 ? hz[8] : hz[r];
}

static uint32_t to_bcd(int v) {
	return ((v / 10) << 4) | (v % 10);
}

static const int daysInMonth[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

static int month_days(const PS* ps) {
	int d = daysInMonth[(ps->rtcMon - 1) % 12];
	int y = 1900 + ps->rtcYear + (ps->rtcYear < 80 ? 100 : 0);
	if (ps->rtcMon == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) {
		d = 29;
	}
	return d;
}

static void rtc_tick_second(PS* ps) {
	if (++ps->rtcSec < 60) return;
	ps->rtcSec = 0;
	if (++ps->rtcMin < 60) return;
	ps->rtcMin = 0;
	if (++ps->rtcHour < 24) return;
	ps->rtcHour = 0;
	ps->rtcDow = ps->rtcDow % 7 + 1;
	if (++ps->rtcDay <= month_days(ps)) return;
	ps->rtcDay = 1;
	if (++ps->rtcMon <= 12) return;
	ps->rtcMon = 1;
	ps->rtcYear = (ps->rtcYear + 1) % 100;
}

static void rebuild_virtual(PS* ps) {
	/* F_BANK_VAL[p] = banco virtual donde aparece el banco físico p (8 KB). */
	memset(ps->virt, 0xFF, sizeof(ps->virt));
	ps->virtValid = 0;
	for (int p = 0; p < 16; ++p) {
		if (ps->fBankFlg & (1u << p)) {
			int v = ps->fBankVal[p] & 0xF;
			memcpy(ps->virt + v * 0x2000, ps->flash + p * 0x2000, 0x2000);
			ps->virtValid |= 1u << v;
		}
	}
}

static void refresh_active(PS* ps) {
	ps->cpu.memory.setActiveRegion(&ps->cpu, ps->cpu.gprs[ARM_PC]);
}

/* ------------------------------------------------------------------ */
/* Interrupciones                                                      */
/* ------------------------------------------------------------------ */

static uint32_t latch_eff(const PS* ps) {
	/* Los botones NO se reflejan en INT_LATCH mientras están pulsados: el callback de IRQ del
	 * BIOS sale por una rama temprana si ve el bit 0..4 puesto y entonces nunca atiende el
	 * Timer0 (el GUI se quedaba sin avanzar y solo aceptaba FIRE en instantes sueltos). */
	return ps->latch;
}

static uint32_t int_input(const PS* ps) {
	return (ps->buttons & INT_BTN_MASK) | (ps->rtcLevel ? INT_RTC : 0);
}

static void request_event(PS* ps) {
	ps->cpu.nextEvent = ps->cpu.cycles; /* reevaluar interrupciones tras esta instrucción */
}

/* ------------------------------------------------------------------ */
/* Registros de E/S                                                    */
/* ------------------------------------------------------------------ */

#ifdef PS_TRACE
extern int ps_trace_reads;
static uint32_t io_read32_impl(PS* ps, uint32_t addr);
static uint32_t io_read32(PS* ps, uint32_t addr) {
	uint32_t v = io_read32_impl(ps, addr);
	if (ps_trace_reads && ((addr == 0x0A000000) || (addr == 0x0A000004))) printf("  R %08x -> %08x (pc=%08x cyc=%d)\n", addr, v, ps->cpu.gprs[ARM_PC], ps->cpu.cycles);
	return v;
}
static uint32_t io_read32_impl(PS* ps, uint32_t addr) {
#else
static uint32_t io_read32(PS* ps, uint32_t addr) {
#endif
	uint32_t off = addr & 0xFFFFFF;
	switch (addr >> 24) {
	case 0x06:
		if (off == 0x00) return ps->fCtrl | 1; /* el BIOS espera bit0=1 tras escribir 2 (MAME hace igual) */
		if (off == 0x04) return ps->fStat;
		if (off == 0x08) return ps->fBankFlg;
		if (off == 0x0C) return ps->fWait1;
		if (off == 0x10) return ps->fWait2 | 4; /* bit2: listo (no ocupado) */
		if (off >= 0x100 && off < 0x140) return ps->fBankVal[(off - 0x100) >> 2];
		if (off >= 0x300 && off < 0x400) {
			uint32_t v;
			memcpy(&v, ps->extra + (off & 0xFC), 4);
			return v;
		}
		return 0;
	case 0x0A:
		if (off < 0x800000) {
			switch (off & 0x1C) {
			case 0x00: return latch_eff(ps);
			case 0x04: return int_input(ps);
			default: return ps->mask; /* 08h y espejos */
			}
		} else {
			int t = off >= 0x800030 ? 0 : (off >> 4) & 3;
			int reg = off & 0xC;
			if (t > 2 || reg == 0xC) { t = 0; reg = 0; }
			if (reg == 0) return ps->tReload[t];
			if (reg == 4) return ps->tCount[t];
			return ps->tMode[t];
		}
	case 0x0B:
		if (off < 0x800000) {
			if (off == 0) {
				/* [GUESS] La doc se contradice sobre la polaridad del bit4
				 * (0=ocupado/1=listo vs. "esperar a que sea 0"). Alterna en cada
				 * lectura para que un bucle de espera termine con cualquier polaridad. */
				ps->clkToggle ^= 0x10;
				return (ps->clkMode & 0xF) | ps->clkToggle;
			}
			return 0;
		}
		switch (off & 0xC) {
		case 0x0: return ps->rtcMode;
		case 0x8:
			return to_bcd(ps->rtcSec) | (to_bcd(ps->rtcMin) << 8) | (to_bcd(ps->rtcHour) << 16) |
			       ((uint32_t) ps->rtcDow << 24);
		case 0xC:
			return to_bcd(ps->rtcDay) | (to_bcd(ps->rtcMon) << 8) | (to_bcd(ps->rtcYear) << 16);
		}
		return 0;
	case 0x0C:
		if (off == 0x14) return 1; /* COM_STAT2: listo */
		return 0; /* COM / IRDA: sin PSX ni infrarrojos conectados */
	case 0x0D:
		if (off == 0x000) return ps->lcdMode;
		if (off == 0x004) return ps->lcdCal;
		if (off >= 0x100 && off < 0x180) {
			uint32_t v;
			memcpy(&v, ps->vram + (off - 0x100), 4);
			return v;
		}
		if (off == 0x800000) return ps->iopCtrl;
		if (off == 0x800004) return ps->iopStop;
		/* IOP_DATA.4: estado de acople (docked). nocash lo midió "siempre 1" con el
		 * cable XBOO conectado; DOOM lo usa para rotar la pantalla y saltarse el
		 * SWI 04h (que reajusta Timer0 a ~30 Hz), así que en modo portátil es 0. */
		if (off == 0x80000C) return 0;
		if (off == 0x800010) return ps->dacCtrl;
		if (off == 0x800020) return ps->battCtrl;
		return 0;
	}
	return 0;
}

#ifdef PS_TRACE
#include <stdio.h>
int ps_trace_on;
int ps_trace_reads;
#endif
static void io_write32(PS* ps, uint32_t addr, uint32_t v) {
	uint32_t off = addr & 0xFFFFFF;
#ifdef PS_TRACE
	if (ps_trace_on) printf("  W %08x <- %08x  (pc=%08x)\n", addr, v, ps->cpu.gprs[ARM_PC]);
#endif
	switch (addr >> 24) {
	case 0x06:
		if (off == 0x00) {
			ps->fCtrl = v;
			if ((v & 3) == 3 && ps->romAtZero) {
				ps->romAtZero = 0; /* "Replace ROM at 00000000h by RAM" */
				refresh_active(ps);
			}
		} else if (off == 0x08) {
			ps->fBankFlg = v & 0xFFFF;
			rebuild_virtual(ps);
		} else if (off == 0x0C) {
			ps->fWait1 = v;
		} else if (off == 0x10) {
			ps->fWait2 = v;
			if (v == 0 && ps->flashSeq == 3) {
				ps->flashSeq = 0; /* fin de escritura */
				rebuild_virtual(ps);
			}
		} else if (off >= 0x100 && off < 0x140) {
			ps->fBankVal[(off - 0x100) >> 2] = v & 0xF;
			rebuild_virtual(ps);
		}
		break;
	case 0x0A:
		if (off < 0x800000) {
			if (off == 0x08) ps->mask |= v & 0x3FFF;
			else if (off == 0x0C) ps->mask &= ~v;
			else if (off == 0x10) ps->latch &= ~v;
			request_event(ps);
		} else {
			int t = (off >> 4) & 3;
			int reg = off & 0xC;
			if (off >= 0x800030 || t > 2 || reg == 0xC) break;
			if (reg == 0) {
				ps->tReload[t] = v & 0xFFFF;
				if (!(ps->tMode[t] & 4)) ps->tCount[t] = v & 0xFFFF; /* [GUESS] */
			} else if (reg == 4) {
				ps->tCount[t] = v & 0xFFFF;
			} else {
				ps->tMode[t] = v & 7;
				ps->tAcc[t] = 0;
			}
		}
		break;
	case 0x0B:
		if (off < 0x800000) {
			if (off == 0) {
				ps->clkMode = v & 0xF;
			} else if (off == 4 && (v & 1)) {
				ps->cpu.halted = 1; /* CLK_STOP: dormir hasta una interrupción */
				request_event(ps);
			}
		} else if ((off & 0xC) == 0) {
			ps->rtcMode = v & 0xF;
			ps->rtcPaused = v & 1;
		} else if ((off & 0xC) == 4 && ps->rtcPaused && ps->rtcAdjReady) {
			/* El BIOS escribe RTC_ADJUST dos veces seguidas por vuelta; en el hardware solo
			 * suma 1 (hay que esperar a la señal del RTC). Con +1 por escritura nunca
			 * alcanzaría un valor de diferente paridad y se colgaría. */
			ps->rtcAdjReady = 0;
			switch ((ps->rtcMode >> 1) & 7) {
			case 0: ps->rtcSec = (ps->rtcSec + 1) % 60; break;
			case 1: ps->rtcMin = (ps->rtcMin + 1) % 60; break;
			case 2: ps->rtcHour = (ps->rtcHour + 1) % 24; break;
			case 3: ps->rtcDow = ps->rtcDow % 7 + 1; break;
			case 4: ps->rtcDay = ps->rtcDay % month_days(ps) + 1; break;
			case 5: ps->rtcMon = ps->rtcMon % 12 + 1; break;
			case 6: ps->rtcYear = (ps->rtcYear + 1) % 100; break;
			}
		}
		break;
	case 0x0D:
		if (off == 0x000) ps->lcdMode = v;
		else if (off == 0x004) ps->lcdCal = v & 0x3F;
		else if (off >= 0x100 && off < 0x180) memcpy(ps->vram + (off - 0x100), &v, 4);
		else if (off == 0x800000) ps->iopCtrl = v;
		else if (off == 0x800004) { ps->iopStop |= v; if (v & 0x20) ps->soundOn = 0; }
		else if (off == 0x800008) { ps->iopStop &= ~v; if (v & 0x20) ps->soundOn = 1; }
		else if (off == 0x800010) ps->dacCtrl = v;
		else if (off == 0x800014) {
			ps->dacLevel = (int8_t) ((v >> 8) & 0xFF);
			if (ps->nevents < MAX_AUDIO_EVENTS) {
				ps->events[ps->nevents].cycle = ps->cpu.cycles;
				ps->events[ps->nevents].level = ps->dacLevel;
				ps->nevents++;
			}
		} else if (off == 0x800020) ps->battCtrl = v;
		break;
	}
}

/* ------------------------------------------------------------------ */
/* Bus de memoria                                                      */
/* ------------------------------------------------------------------ */

static const uint8_t* rom_ptr(PS* ps, uint32_t addr, uint32_t* maskOut) {
	switch (addr >> 24) {
	case 0x00:
		if (ps->romAtZero) { *maskOut = PS_BIOS_SIZE - 1; return ps->bios; }
		*maskOut = PS_RAM_SIZE - 1; return ps->ram;
	case 0x02:
		if (addr < 0x02020000) { *maskOut = PS_FLASH_SIZE - 1; return ps->virt; }
		break;
	case 0x04: *maskOut = PS_BIOS_SIZE - 1; return ps->bios;
	case 0x08: *maskOut = PS_FLASH_SIZE - 1; return ps->flash;
	}
	return NULL;
}

static uint32_t mem_read(PS* ps, uint32_t addr, int size, int* wait) {
	uint32_t mask;
	const uint8_t* p = rom_ptr(ps, addr, &mask);
	if (p) {
		*wait += (addr >> 24) == 0 && !ps->romAtZero ? 0 : 1;
		/* El 8 bit sobre BIOS/FLASH da "garbage_byte" en el hardware real; aquí se
		 * devuelve el byte real (los juegos de Rockman dependen del garbage). */
		uint32_t o = addr & mask;
		uint32_t v = 0;
		memcpy(&v, p + (o & ~(uint32_t) (size - 1)), size);
		return v;
	}
	*wait += 1;
	uint32_t word = io_read32(ps, addr & ~3u);
	return word >> ((addr & 3) * 8);
}

static void flash_write16(PS* ps, uint32_t a, uint16_t v) {
	uint32_t o = a & (PS_FLASH_SIZE - 1);
	if (ps->flashSeq == 3) {
		if (ps->fWait2 & 0x40) {
			memcpy(ps->extra + (a & 0xFE), &v, 2); /* escritura de cabecera (F_SN/F_CAL) */
		} else {
			memcpy(ps->flash + (o & ~1u), &v, 2); /* la página se reescribe (auto-borrado) */
		}
		return;
	}
	/* Secuencia de desbloqueo: [80055AAh]=FFAAh, [8002A54h]=FF55h, [80055AAh]=FFA0h */
	if (ps->flashSeq == 0 && o == 0x55AA && (v & 0xFF) == 0xAA) ps->flashSeq = 1;
	else if (ps->flashSeq == 1 && o == 0x2A54 && (v & 0xFF) == 0x55) ps->flashSeq = 2;
	else if (ps->flashSeq == 2 && o == 0x55AA && (v & 0xFF) == 0xA0) ps->flashSeq = 3;
	else ps->flashSeq = 0;
}

static void mem_write(PS* ps, uint32_t addr, int size, uint32_t v, int* wait) {
	uint32_t region = addr >> 24;
	if (region == 0x00) {
		if (!ps->romAtZero) {
			memcpy(ps->ram + (addr & (PS_RAM_SIZE - 1) & ~(uint32_t) (size - 1)), &v, size);
		}
		return;
	}
	*wait += 1;
	if (region == 0x08) {
		if (size >= 2) flash_write16(ps, addr, (uint16_t) v);
		return;
	}
	if (region == 0x0D && (addr & 0xFFFFFF) >= 0x100 && (addr & 0xFFFFFF) < 0x180) {
		memcpy(ps->vram + (((addr & 0xFFFFFF) - 0x100) & ~(uint32_t) (size - 1)), &v, size);
		return;
	}
	if (region == 0x0D && (addr & 0xFFFFFF) < 8) {
		/* LCD_MODE/LCD_CAL: se escriben a menudo por bytes -> mezclar */
		uint32_t cur = io_read32(ps, addr & ~3u);
		uint32_t sh = (addr & 3) * 8;
		uint32_t m = (size == 4 ? 0xFFFFFFFFu : ((1u << (size * 8)) - 1)) << sh;
		io_write32(ps, addr & ~3u, (cur & ~m) | ((v << sh) & m));
		return;
	}
	io_write32(ps, addr & ~3u, v << ((addr & 3) * 8));
}

static uint32_t cb_load32(struct ARMCore* cpu, uint32_t a, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	uint32_t v = mem_read(ps, a & ~3u, 4, &w);
	if (cc) *cc += w;
	return (a & 3) ? (v >> ((a & 3) * 8)) | (v << (32 - (a & 3) * 8)) : v;
}

static uint32_t cb_load16(struct ARMCore* cpu, uint32_t a, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	uint32_t v = mem_read(ps, a & ~1u, 2, &w) & 0xFFFF;
	if (cc) *cc += w;
	return (a & 1) ? (v >> 8) | (v << 24) : v;
}

static uint32_t cb_load8(struct ARMCore* cpu, uint32_t a, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	uint32_t v = mem_read(ps, a, 1, &w) & 0xFF;
	if (cc) *cc += w;
	return v;
}

static void cb_store32(struct ARMCore* cpu, uint32_t a, int32_t v, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	mem_write(ps, a & ~3u, 4, (uint32_t) v, &w);
	if (cc) *cc += w;
}

static void cb_store16(struct ARMCore* cpu, uint32_t a, int16_t v, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	mem_write(ps, a & ~1u, 2, (uint16_t) v, &w);
	if (cc) *cc += w;
}

static void cb_store8(struct ARMCore* cpu, uint32_t a, int8_t v, int* cc) {
	PS* ps = (PS*) cpu->master;
	int w = 0;
	mem_write(ps, a, 1, (uint8_t) v, &w);
	if (cc) *cc += w;
}

static uint32_t cb_ldm(struct ARMCore* cpu, uint32_t address, int mask, enum LSMDirection dir, int* cc) {
	PS* ps = (PS*) cpu->master;
	int offset = 4, popcount = 0, wait = 0, w = 0;
	if (dir & LSM_D) {
		offset = -4;
		popcount = __builtin_popcount(mask & 0xFFFF);
		address -= (popcount << 2) - 4;
	}
	if (dir & LSM_B) address += offset;
	uint32_t misalign = address & 3;
	address &= ~3u;
	if (!mask) { /* lista vacía: carga PC y avanza 0x40 (comportamiento ARM7TDMI) */
		cpu->gprs[ARM_PC] = mem_read(ps, address, 4, &w);
		address += 64;
	}
	for (int i = 0; i < 16; ++i) {
		if (mask & (1 << i)) {
			cpu->gprs[i] = mem_read(ps, address, 4, &w);
			address += 4;
		}
	}
	wait = w;
	if (cc) *cc += wait + 1;
	if (dir & LSM_B) address -= offset;
	if (dir & LSM_D) address -= (popcount << 2) + 4;
	return address | misalign;
}

static uint32_t cb_stm(struct ARMCore* cpu, uint32_t address, int mask, enum LSMDirection dir, int* cc) {
	PS* ps = (PS*) cpu->master;
	int offset = 4, popcount = 0, w = 0;
	if (dir & LSM_D) {
		offset = -4;
		popcount = __builtin_popcount(mask & 0xFFFF);
		address -= (popcount << 2) - 4;
	}
	if (dir & LSM_B) address += offset;
	uint32_t misalign = address & 3;
	address &= ~3u;
	if (!mask) {
		mem_write(ps, address, 4, cpu->gprs[ARM_PC] + (cpu->executionMode == MODE_ARM ? 4 : 2), &w);
		address += 64;
	}
	for (int i = 0; i < 16; ++i) {
		if (mask & (1 << i)) {
			mem_write(ps, address, 4, (uint32_t) cpu->gprs[i], &w);
			address += 4;
		}
	}
	if (cc) *cc += w + 1;
	if (dir & LSM_B) address -= offset;
	if (dir & LSM_D) address -= (popcount << 2) + 4;
	return address | misalign;
}

static int32_t cb_stall(struct ARMCore* cpu, int32_t wait) {
	(void) cpu;
	return wait;
}

static void cb_set_active(struct ARMCore* cpu, uint32_t address) {
	PS* ps = (PS*) cpu->master;
	uint32_t mask;
	const uint8_t* p = rom_ptr(ps, address, &mask);
	struct ARMMemory* m = &cpu->memory;
	int ram = (address >> 24) == 0 && !ps->romAtZero;
	if (!p) {
		p = ps->zero;
		mask = 0;
	}
	m->activeRegion = (const uint32_t*) p;
	m->activeMask = mask;
	if (cpu->executionMode == MODE_ARM) m->activeMask &= ~2u; else m->activeMask |= 2u;
	/* Estados de espera: RAM 1 ciclo; FLASH 2 ciclos en ARM y 1 en THUMB. BIOS: [GUESS] igual que FLASH. */
	uint32_t w32 = ram ? 0 : 1;
	m->activeSeqCycles32 = m->activeNonseqCycles32 = w32;
	m->activeSeqCycles16 = m->activeNonseqCycles16 = 0;
}

/* ------------------------------------------------------------------ */
/* Manejadores de interrupción de la CPU                               */
/* ------------------------------------------------------------------ */

static void ih_reset(struct ARMCore* cpu) { (void) cpu; }
static void ih_swi(struct ARMCore* cpu, int imm) { (void) imm; ARMRaiseSWI(cpu); }
static void ih_illegal(struct ARMCore* cpu, uint32_t op) { (void) op; ARMRaiseUndefined(cpu); }
static void ih_bkpt(struct ARMCore* cpu, int imm) { (void) imm; ARMRaiseUndefined(cpu); }
static void ih_readcpsr(struct ARMCore* cpu) { cpu->nextEvent = cpu->cycles; }

static void advance_peripherals(PS* ps, int32_t elapsed) {
	uint32_t hz = clock_hz(ps->clkMode);

	/* Timers: contadores de 16 bits que decrementan; fuente = reloj del sistema / divisor. */
	uint32_t divs[4] = {2, 32, 512, 2};
	/* [COMPAT] Los juegos de tarjeta heredan el divisor del BIOS (÷512) pero DOOM
	 * programa Timer0 con 62500 esperando ~32 Hz (÷2). Con el modelo documentado
	 * tardaría ~8 s por frame. En modo "timers rápidos", mientras el PC está en el
	 * código del juego (02xxxxxxh), el divisor 2 pasa a ÷2. El BIOS no se ve afectado. */
	if (ps->fastTimers && ps->inGame) divs[2] = 2;
	static const uint32_t bits[3] = {INT_T0, INT_T1, INT_T2};
	for (int t = 0; t < 3; ++t) {
		if (!(ps->tMode[t] & 4)) continue;
		uint32_t div = divs[ps->tMode[t] & 3];
		ps->tAcc[t] += (uint32_t) elapsed;
		uint32_t ticks = ps->tAcc[t] / div;
		ps->tAcc[t] %= div;
		while (ticks) {
			if (ticks <= ps->tCount[t]) {
				ps->tCount[t] -= ticks;
				ticks = 0;
			} else {
				ticks -= ps->tCount[t] + 1;
				ps->tCount[t] = ps->tReload[t];
				ps->latch |= bits[t];
			}
		}
	}

	/* RTC: 1 Hz en marcha; 4096 Hz en pausa (INT 9). */
	ps->rtcNs += (uint64_t) elapsed * 1000000000ull / hz;
	uint64_t period = ps->rtcPaused ? 1000000000ull / 4096 : 1000000000ull;
	while (ps->rtcNs >= period) {
		ps->rtcNs -= period;
		if (!ps->rtcPaused) rtc_tick_second(ps);
		ps->latch |= INT_RTC; /* flanco de subida */
		ps->rtcAdjReady = 1;
	}
	/* INT_INPUT.9: onda cuadrada; alta durante la primera mitad del periodo. */
	ps->rtcLevel = ps->rtcNs < period / 2;
}

void (*ps_debug_hook)(PS*);
/* Paso de eventos por TIEMPO (~30 us), no por ciclos fijos: con la CPU lenta (63 kHz..)
 * 128 ciclos duran milisegundos y la señal del RTC (4096 Hz) se muestrearía con aliasing,
 * pareciendo quedarse siempre en 0 (el BIOS se quedaba esperando en SetBcdDateTime). */
static int32_t event_quantum(const PS* ps) {
	int32_t q = (int32_t) (clock_hz(ps->clkMode) / 32768);
	return q < 1 ? 1 : (q > QUANTUM ? QUANTUM : q);
}

static void ih_process_events(struct ARMCore* cpu) {
	PS* ps = (PS*) cpu->master;
	if (ps_debug_hook) ps_debug_hook(ps);
	for (;;) {
		if (!cpu->halted) ps->inGame = (cpu->gprs[ARM_PC] >> 24) == 2;
		int32_t elapsed = cpu->cycles - ps->lastCycles;
		ps->lastCycles = cpu->cycles;
		if (elapsed > 0) advance_peripherals(ps, elapsed);

		uint32_t pend = latch_eff(ps) & ps->mask;
		if (pend) {
			cpu->halted = 0; /* despierta aunque las interrupciones estén enmascaradas en CPSR */
			if ((pend & INT_FIQ_MASK) && !cpu->cpsr.f) {
				ARMRaiseFIQ(cpu);
			} else if ((pend & ~INT_FIQ_MASK) && !cpu->cpsr.i) {
				ARMRaiseIRQ(cpu);
			}
		}

		if (cpu->halted) {
			if (cpu->cycles >= ps->frameTarget) {
				cpu->nextEvent = cpu->cycles; /* terminar el frame durmiendo */
				return;
			}
			cpu->cycles += event_quantum(ps);
			continue;
		}
		cpu->nextEvent = cpu->cycles + event_quantum(ps);
		return;
	}
}

/* ------------------------------------------------------------------ */
/* API pública                                                         */
/* ------------------------------------------------------------------ */

static void master_noop_init(void* cpu, struct mCPUComponent* c) { (void) cpu; (void) c; }
static void master_noop_deinit(struct mCPUComponent* c) { (void) c; }

PS* ps_create(void) {
	PS* ps = calloc(1, sizeof(PS));
	if (!ps) return NULL;
	ps->master.init = master_noop_init;
	ps->master.deinit = master_noop_deinit;
	memset(ps->flash, 0xFF, sizeof(ps->flash));

	struct ARMCore* cpu = &ps->cpu;
	ARMSetComponents(cpu, &ps->master, 0, NULL);
	cpu->memory.load32 = cb_load32;
	cpu->memory.load16 = cb_load16;
	cpu->memory.load8 = cb_load8;
	cpu->memory.store32 = cb_store32;
	cpu->memory.store16 = cb_store16;
	cpu->memory.store8 = cb_store8;
	cpu->memory.loadMultiple = cb_ldm;
	cpu->memory.storeMultiple = cb_stm;
	cpu->memory.stall = cb_stall;
	cpu->memory.setActiveRegion = cb_set_active;
	cpu->memory.accessSource = mACCESS_UNKNOWN;
	cpu->irqh.reset = ih_reset;
	cpu->irqh.processEvents = ih_process_events;
	cpu->irqh.swi16 = ih_swi;
	cpu->irqh.swi32 = ih_swi;
	cpu->irqh.hitIllegal = ih_illegal;
	cpu->irqh.bkpt16 = ih_bkpt;
	cpu->irqh.bkpt32 = ih_bkpt;
	cpu->irqh.readCPSR = ih_readcpsr;
	cpu->irqh.hitStub = ih_illegal;
	ARMInit(cpu);
	ps_reset(ps);
	return ps;
}

void ps_destroy(PS* ps) {
	if (!ps) return;
	ARMDeinit(&ps->cpu);
	free(ps);
}

int ps_load_bios(PS* ps, const uint8_t* data, size_t len) {
	if (len != PS_BIOS_SIZE) return -1;
	/* Los BIOS reales llevan "Cxxx" en 1DFCh (kernel) y "Jxxx" en 3FFCh (GUI). */
	if (data[0x1DFC] != 'C' || data[0x3FFC] != 'J') return -2;
	memcpy(ps->bios, data, len);
	ps->biosLoaded = 1;
	ps_reset(ps);
	return 0;
}

/* --- Tarjeta de memoria ------------------------------------------- */

static void frame_checksum(uint8_t* f) {
	uint8_t x = 0;
	for (int i = 0; i < 127; ++i) x ^= f[i];
	f[127] = x;
}

static void build_card_from_exec(PS* ps, const uint8_t* data, size_t len) {
	uint8_t* c = ps->flash;
	memset(c, 0x00, PS_FLASH_SIZE);
	/* Cabecera "MC" (frame 0) */
	c[0] = 'M'; c[1] = 'C'; frame_checksum(c);
	/* Frames 1..15: directorio (todas libres por defecto) */
	for (int i = 1; i <= 15; ++i) {
		uint8_t* f = c + i * 128;
		f[0] = 0xA0;
		f[8] = 0xFF; f[9] = 0xFF;
		frame_checksum(f);
	}
	/* Frames 16..35: lista de sectores defectuosos (ninguno) */
	for (int i = 16; i <= 35; ++i) {
		uint8_t* f = c + i * 128;
		memset(f, 0, 128);
		f[0] = f[1] = f[2] = f[3] = 0xFF;
		f[8] = f[9] = 0xFF;
		frame_checksum(f);
	}
	/* Frames 36..62: sectores de reemplazo sin usar */
	for (int i = 36; i <= 62; ++i) memset(c + i * 128, 0xFF, 128);
	memcpy(c + 63 * 128, c, 128); /* frame de prueba de escritura */

	int blocks = (int) ((len + 0x1FFF) / 0x2000);
	if (blocks > 15) blocks = 15;
	static const char name[20] = {'B','E','S','L','E','S','P','1','2','3','4','5','P','O','K','E','T','D','R','D'};
	for (int b = 0; b < blocks; ++b) {
		uint8_t* f = c + (b + 1) * 128;
		f[0] = b == 0 ? 0x51 : (b == blocks - 1 ? 0x53 : 0x52);
		uint32_t size = b == 0 ? (uint32_t) blocks * 0x2000 : 0;
		memcpy(f + 4, &size, 4);
		uint16_t next = b == blocks - 1 ? 0xFFFF : (uint16_t) b + 1; /* índice 0..14 del siguiente bloque de datos */
		memcpy(f + 8, &next, 2);
		if (b == 0) memcpy(f + 10, name, 20);
		frame_checksum(f);
		size_t n = len - (size_t) b * 0x2000;
		memcpy(c + (b + 1) * 0x2000, data + (size_t) b * 0x2000, n > 0x2000 ? 0x2000 : n);
	}
}

int ps_load_card(PS* ps, const uint8_t* data, size_t len) {
	if (len == PS_FLASH_SIZE) {
		memcpy(ps->flash, data, len);
	} else if (len == PS_FLASH_SIZE + 3904) { /* .gme (DexDrive) */
		memcpy(ps->flash, data + 3904, PS_FLASH_SIZE);
	} else if (len == PS_FLASH_SIZE + 128) { /* .vmp */
		memcpy(ps->flash, data + 128, PS_FLASH_SIZE);
	} else if (len >= 0x100 && len <= 15 * 0x2000 && data[0] == 'S' && data[1] == 'C') {
		build_card_from_exec(ps, data, len);
	} else {
		return -1;
	}
	rebuild_virtual(ps);
	ps_reset(ps);
	return 0;
}

void ps_reset(PS* ps) {
	/* La RAM tiene batería: se conserva. Todo lo demás vuelve al estado de reset. */
	ps->romAtZero = 1;
	ps->fCtrl = ps->fStat = ps->fWait1 = ps->fWait2 = 0;
	ps->fBankFlg = 0;
	memset(ps->fBankVal, 0, sizeof(ps->fBankVal));
	ps->flashSeq = 0;
	rebuild_virtual(ps);
	ps->latch = ps->mask = 0;
	memset(ps->tReload, 0, sizeof(ps->tReload));
	memset(ps->tCount, 0, sizeof(ps->tCount));
	memset(ps->tMode, 0, sizeof(ps->tMode));
	memset(ps->tAcc, 0, sizeof(ps->tAcc));
	ps->clkMode = 7;
	ps->rtcPaused = 0;
	ps->rtcMode = 0;
	ps->rtcNs = 0;
	ps->rtcLevel = 1;
	ps->rtcAdjReady = 1;
	if (ps->rtcDay == 0) { /* primer arranque: 1 de enero de 1999, 00:00:00 (sábado) */
		ps->rtcSec = ps->rtcMin = ps->rtcHour = 0;
		ps->rtcDow = 6; ps->rtcDay = 1; ps->rtcMon = 1; ps->rtcYear = 99;
	}
	ps->lcdMode = ps->lcdCal = 0;
	memset(ps->vram, 0, sizeof(ps->vram));
	ps->dacCtrl = 0; ps->soundOn = 0; ps->dacLevel = 0;
	ps->iopCtrl = ps->iopStop = ps->battCtrl = 0;
	ps->nevents = 0;
	ps->inGame = 0;
	ps->lastCycles = 0;
	ps->frameStart = ps->frameTarget = 0;

	struct ARMCore* cpu = &ps->cpu;
	ARMReset(cpu); /* PC=0: con ROM espejada en 0 arranca el BIOS */
	/* El reset real deja la CPU en modo Supervisor con IRQ y FIQ desactivados. */
	ARMSetPrivilegeMode(cpu, MODE_SUPERVISOR);
	cpu->cpsr.priv = MODE_SUPERVISOR;
	cpu->cpsr.i = 1;
	cpu->cpsr.f = 1;
}

void ps_set_buttons(PS* ps, uint8_t mask) {
	uint32_t now = mask & INT_BTN_MASK;
	uint32_t pressed = now & ~ps->buttons;
	ps->buttons = now;
	/* Solo se registra el flanco si el software habilitó la interrupción de ese botón
	 * (p. ej. un juego que duerme con CLK_STOP hasta que se pulse algo). */
	if (pressed & ps->mask) {
		ps->latch |= pressed & ps->mask;
		ps->cpu.nextEvent = ps->cpu.cycles;
	}
}

void ps_run_frame(PS* ps) {
	struct ARMCore* cpu = &ps->cpu;
	int32_t frameCycles = (int32_t) (clock_hz(ps->clkMode) / PS_FPS);
	ps->nevents = 0;
	ps->frameStart = cpu->cycles;
	ps->frameTarget = cpu->cycles + frameCycles;
	if (ps->biosLoaded) {
		/* Guarda de seguridad: aunque el código emulado se cuelgue, un frame siempre termina
		 * y la UI nunca queda bloqueada esperando el candado. */
		int guard = 0;
		while (cpu->cycles < ps->frameTarget && ++guard < 2000000) {
			ARMRunLoop(cpu);
		}
		if (cpu->cycles < ps->frameTarget) cpu->cycles = ps->frameTarget;
	} else {
		cpu->cycles = ps->frameTarget;
	}

	/* Audio: mantener a nivel constante el DAC entre escrituras (muestreo a 48 kHz). */
	int e = 0;
	int16_t level = ps->dacLevel;
	for (int i = 0; i < PS_AUDIO_PER_FRAME; ++i) {
		int32_t t = ps->frameStart + (int32_t) ((int64_t) frameCycles * i / PS_AUDIO_PER_FRAME);
		while (e < ps->nevents && ps->events[e].cycle <= t) level = ps->events[e++].level;
		ps->audio[i] = (ps->dacCtrl & 1) && ps->soundOn ? (int16_t) (level * 120) : 0;
	}

	/* Rebasar contadores para que no desborden. */
	int32_t base = cpu->cycles;
	cpu->cycles -= base;
	cpu->nextEvent -= base;
	ps->lastCycles -= base;
	ps->frameStart = ps->frameTarget = 0;
}

void ps_get_pixels(const PS* ps, uint32_t* out, uint32_t on, uint32_t off) {
	uint32_t rows;
	switch (ps->lcdMode & 7) { /* [GUESS] según la tabla de la doc */
	case 1: rows = 0x000000FF; break;
	case 2: rows = 0x0000FF00; break;
	case 3: rows = 0x00FF0000; break;
	case 4: rows = 0xFF000000; break;
	case 5: rows = 0x0000FFFF; break;
	case 6: rows = 0x00FFFF00; break;
	case 7: rows = 0xFFFF0000; break;
	default: rows = 0xFFFFFFFF; break;
	}
	int active = (ps->lcdMode >> 6) & 1;
	int rotate = (ps->lcdMode >> 7) & 1;
	for (int y = 0; y < PS_LCD_H; ++y) {
		uint32_t line;
		memcpy(&line, ps->vram + y * 4, 4);
		for (int x = 0; x < PS_LCD_W; ++x) {
			int bit = (line >> x) & 1;
			int dx = rotate ? PS_LCD_W - 1 - x : x;
			int dy = rotate ? PS_LCD_H - 1 - y : y;
			int lit = active && ((rows >> y) & 1);
			out[dy * PS_LCD_W + dx] = (lit && bit) ? on : off;
		}
	}
}

int ps_get_audio(const PS* ps, int16_t* out, int max) {
	int n = max < PS_AUDIO_PER_FRAME ? max : PS_AUDIO_PER_FRAME;
	memcpy(out, ps->audio, n * sizeof(int16_t));
	return n;
}

uint8_t* ps_flash(PS* ps) { return ps->flash; }
uint8_t* ps_ram(PS* ps) { return ps->ram; }

uint32_t ps_debug_read32(PS* ps, uint32_t addr) {
	int w = 0;
	return mem_read(ps, addr & ~3u, 4, &w);
}
uint32_t ps_debug_pc(const PS* ps) { return ps->cpu.gprs[ARM_PC]; }
uint32_t ps_debug_reg(const PS* ps, int n) { return ps->cpu.gprs[n & 15]; }

void ps_debug_step(PS* ps) {
	ARMRun(&ps->cpu);
}

/* Depuración: salta a 'addr' en modo ARM/usuario con interrupciones activas. */
void ps_debug_jump(PS* ps, uint32_t addr) {
	struct ARMCore* cpu = &ps->cpu;
	ARMSetPrivilegeMode(cpu, MODE_USER);
	cpu->cpsr.priv = MODE_USER;
	cpu->cpsr.i = 0;
	cpu->cpsr.f = 0;
	_ARMSetMode(cpu, MODE_ARM);
	cpu->gprs[ARM_PC] = addr;
	ARMWritePC(cpu);
}
void ps_debug_write32(PS* ps, uint32_t addr, uint32_t v) {
	int w = 0;
	mem_write(ps, addr, 4, v, &w);
}

void ps_set_fast_timers(PS* ps, int on) { ps->fastTimers = on != 0; }

uint32_t ps_debug_halted(const PS* ps) { return ps->cpu.halted; }

/* Reset total: como quitar la pila. Borra la RAM respaldada y el RTC (el BIOS vuelve a "Hello"). */
void ps_cold_reset(PS* ps) {
	memset(ps->ram, 0, sizeof(ps->ram));
	ps->rtcDay = 0;
	ps_reset(ps);
}
