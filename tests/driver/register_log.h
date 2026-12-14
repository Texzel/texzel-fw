/*
 * A register file in ordinary memory that remembers every store made to it, in order.
 *
 * The I2S registers of the hal_espressif headers are bit fields of a volatile struct at a fixed address (I2S0). On the computer the
 * struct lives in a page of its own that is write protected; a store faults, the handler notes the address, lets the one instruction
 * go through (the x86 trap flag) and notes the word it wrote. What a test sees is the sequence of 32 bit stores, which is what the
 * peripheral would see. Built with -fstrict-volatile-bitfields every bit field store is one 32 bit store, whatever the compiler version.
 *
 * Two bits are the peripheral's, not the software's: rx_update and tx_update clear themselves once the configuration is latched,
 * and the HAL waits for that (while (hw->rx_conf.rx_update);). The handler clears them after noting the store.
 */
#ifndef REGISTER_LOG_H_
#define REGISTER_LOG_H_

#include <stddef.h>
#include <stdint.h>

#define REGLOG_MARK 0xffffu        /* offset of a marker entry; its value is the marker's number */

struct reg_write {
	uint16_t offset;           /* byte offset in the I2S block (or REGLOG_MARK) */
	uint32_t value;            /* the word after the store */
};

/* 1 when stores can be recorded on this computer (x86-64 Linux), 0 when the tests have to be skipped */
int reglog_supported(void);

/* Install the handlers and write protect the register page; clear the registers and the log */
void reglog_start(void);

/* Clear the registers (to zero, as after a reset) and the log, keep the protection */
void reglog_clear(void);

/* Append a marker so a log can be read in phases (configure, start, stop) */
void reglog_mark(uint32_t number);

size_t reglog_count(void);
const struct reg_write *reglog_entries(void);

/* The registers as they are now, as words from offset 0 */
const uint32_t *reglog_image(size_t *words);

#endif
