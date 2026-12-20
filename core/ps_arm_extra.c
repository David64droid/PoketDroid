/* PoketDroid - ARMRaiseFIQ, que mGBA no tiene (la GBA no usa FIQ).
 * La PocketStation sí: COM (INT 6) y Timer 2 (INT 13) van por FIQ.
 * Escrito siguiendo ARMRaiseIRQ de mgba-arm/src/arm.c. */
#include <mgba/internal/arm/arm.h>
#include <mgba/internal/arm/isa-inlines.h>

void ARMRaiseFIQ(struct ARMCore* cpu) {
	if (cpu->cpsr.f) {
		return;
	}
	union PSR cpsr = cpu->cpsr;
	int instructionWidth = cpu->executionMode == MODE_THUMB ? WORD_SIZE_THUMB : WORD_SIZE_ARM;
	ARMSetPrivilegeMode(cpu, MODE_FIQ);
	cpu->cpsr.priv = MODE_FIQ;
	cpu->gprs[ARM_LR] = cpu->gprs[ARM_PC] - instructionWidth + WORD_SIZE_ARM;
	cpu->gprs[ARM_PC] = BASE_FIQ;
	_ARMSetMode(cpu, MODE_ARM);
	cpu->cycles += ARMWritePC(cpu);
	cpu->spsr = cpsr;
	cpu->cpsr.i = 1;
	cpu->cpsr.f = 1;
	cpu->halted = 0;
}
