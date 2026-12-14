/* What sim/mf_sim_host.c offers the Zephyr side of the native_sim stand ins (it runs in the host context, see that file). */
#ifndef MF_SIM_HOST_H
#define MF_SIM_HOST_H

#include <stddef.h>
#include <stdint.h>

int mf_host_card_open(const char *path, uint64_t sectors, int fresh);
int mf_host_card_read(int fd, uint64_t sector, void *buf, uint32_t sectors);
int mf_host_card_write(int fd, uint64_t sector, const void *buf, uint32_t sectors);
int mf_host_card_sync(int fd);
void mf_host_card_close(int fd, const char *path, int remove_file);
size_t mf_host_file_load(const char *path, uint8_t **out);
uint32_t mf_host_now_us(void);
void mf_host_stdout(const char *s, size_t n);

#endif
