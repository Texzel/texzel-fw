/* See register_log.h. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include "hal/i2s_hal.h"
#include "register_log.h"

#define PAGE 4096u
#define MAX_ENTRIES 4096u

/* The register file, alone in its page. -fno-toplevel-reorder keeps the padding after it. */
i2s_dev_t I2S0 __attribute__((aligned(PAGE), section("mf_regs")));
static uint8_t pad0[PAGE - sizeof(i2s_dev_t)] __attribute__((section("mf_regs"), used));
i2s_dev_t I2S1 __attribute__((aligned(PAGE), section("mf_regs")));
static uint8_t pad1[PAGE - sizeof(i2s_dev_t)] __attribute__((section("mf_regs"), used));

static struct reg_write entries[MAX_ENTRIES];
static size_t count;
static uintptr_t pending;           /* the address of the store being single stepped */
static int started;

#if defined(__x86_64__) && defined(__linux__)

#define TRAP_FLAG 0x100u

static void model_hardware(void)
{
	/* the peripheral latches the configuration and clears the bit */
	I2S0.rx_conf.rx_update = 0;
	I2S0.tx_conf.tx_update = 0;
}

static void on_segv(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	uintptr_t addr = (uintptr_t)si->si_addr;
	uintptr_t base = (uintptr_t)&I2S0;

	(void)sig;
	if (addr < base || addr >= base + PAGE) {
		signal(SIGSEGV, SIG_DFL);      /* a real fault: run it again with the default action */
		return;
	}
	pending = addr;
	mprotect((void *)base, PAGE, PROT_READ | PROT_WRITE);
	uc->uc_mcontext.gregs[REG_EFL] |= TRAP_FLAG;
}

static void on_trap(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	uintptr_t base = (uintptr_t)&I2S0;

	(void)sig;
	(void)si;
	uc->uc_mcontext.gregs[REG_EFL] &= ~(greg_t)TRAP_FLAG;
	if (pending != 0) {
		uintptr_t word = pending & ~(uintptr_t)3u;

		if (count < MAX_ENTRIES && word - base < sizeof(i2s_dev_t)) {
			entries[count].offset = (uint16_t)(word - base);
			entries[count].value = *(volatile uint32_t *)word;
			count++;
		}
		pending = 0;
		model_hardware();
	}
	mprotect((void *)base, PAGE, PROT_READ);
}

int reglog_supported(void)
{
	return 1;
}

void reglog_start(void)
{
	struct sigaction sa;

	if (!started) {
		memset(&sa, 0, sizeof(sa));
		sa.sa_sigaction = on_segv;
		sa.sa_flags = SA_SIGINFO | SA_NODEFER;
		sigaction(SIGSEGV, &sa, NULL);
		sa.sa_sigaction = on_trap;
		sigaction(SIGTRAP, &sa, NULL);
		started = 1;
	}
	reglog_clear();
	mprotect((void *)&I2S0, PAGE, PROT_READ);
}

void reglog_clear(void)
{
	mprotect((void *)&I2S0, PAGE, PROT_READ | PROT_WRITE);
	memset((void *)&I2S0, 0, sizeof(I2S0));
	memset((void *)&I2S1, 0, sizeof(I2S1));
	count = 0;
	if (started) {
		mprotect((void *)&I2S0, PAGE, PROT_READ);
	}
}

#else

int reglog_supported(void)
{
	return 0;
}

void reglog_start(void)
{
}

void reglog_clear(void)
{
}

#endif

void reglog_mark(uint32_t number)
{
	if (count < MAX_ENTRIES) {
		entries[count].offset = REGLOG_MARK;
		entries[count].value = number;
		count++;
	}
}

size_t reglog_count(void)
{
	return count;
}

const struct reg_write *reglog_entries(void)
{
	return entries;
}

const uint32_t *reglog_image(size_t *words)
{
	*words = sizeof(i2s_dev_t) / 4;
	return (const uint32_t *)(const void *)&I2S0;
}

void reglog_unused(void)
{
	(void)pad0;
	(void)pad1;
}
