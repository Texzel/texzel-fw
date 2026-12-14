/*
 * The part of the native_sim stand ins that talks to the host: a card in a file and a recording read from a file.
 *
 * Built in the native simulator runner (host) context with the host's C library, not as Zephyr code (see CMakeLists.txt), the same way
 * Zephyr's own flash simulator does it. Nothing here knows about the ring: it moves sectors.
 */
#undef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <nsi_tracing.h>

#define SECTOR 512u

/* Opens (creating when needed) the card file and sizes it. Returns the descriptor, or -1. A file that already has the right size keeps
 * its contents, so a second run sees what the first one wrote. */
int mf_host_card_open(const char *path, uint64_t sectors, int fresh)
{
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | (fresh ? O_TRUNC : 0), (mode_t)0600);
	struct stat st;

	if (fd < 0) {
		nsi_print_warning("card file %s: %s\n", path, strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) != 0 || (uint64_t)st.st_size != sectors * SECTOR) {
		if (ftruncate(fd, (off_t)(sectors * SECTOR)) != 0) {
			nsi_print_warning("card file %s: cannot size it: %s\n", path, strerror(errno));
			close(fd);
			return -1;
		}
	}
	return fd;
}

int mf_host_card_read(int fd, uint64_t sector, void *buf, uint32_t sectors)
{
	ssize_t n = pread(fd, buf, (size_t)sectors * SECTOR, (off_t)(sector * SECTOR));

	return n == (ssize_t)((size_t)sectors * SECTOR) ? 0 : -EIO;
}

int mf_host_card_write(int fd, uint64_t sector, const void *buf, uint32_t sectors)
{
	ssize_t n = pwrite(fd, buf, (size_t)sectors * SECTOR, (off_t)(sector * SECTOR));

	return n == (ssize_t)((size_t)sectors * SECTOR) ? 0 : -EIO;
}

int mf_host_card_sync(int fd)
{
	return fsync(fd) == 0 ? 0 : -EIO;
}

void mf_host_card_close(int fd, const char *path, int remove_file)
{
	if (fd >= 0) {
		close(fd);
	}
	if (remove_file && path) {
		(void)remove(path);
	}
}

/* Reads a whole file into memory. Returns its size in bytes (0 on failure) and the buffer through `out`, which the caller never frees:
 * it lives as long as the run. */
size_t mf_host_file_load(const char *path, uint8_t **out)
{
	FILE *f = fopen(path, "rb");
	long size;
	uint8_t *buf;

	*out = NULL;
	if (!f) {
		nsi_print_warning("audio file %s: %s\n", path, strerror(errno));
		return 0;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = size > 0 ? malloc((size_t)size) : NULL;
	if (buf && fread(buf, 1, (size_t)size, f) != (size_t)size) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*out = buf;
	return buf ? (size_t)size : 0;
}

/* The host's own clock, in microseconds (wrapping): the benchmark times the encoder and the card with it, because the simulated clock
 * does not advance while code runs. */
uint32_t mf_host_now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)((uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u);
}

/* Text to the host's standard output, as it is (the simulated console breaks a line that is longer than its buffer). */
void mf_host_stdout(const char *s, size_t n)
{
	fwrite(s, 1, n, stdout);
	fflush(stdout);
}
