/* SPDX-License-Identifier: Apache-2.0 */
/**
 * @file  syscalls.c
 * @brief newlib 最小系统调用桩 (堆区 [_end, _estack) + _write 转发至 DTS label "console")
 */
#include "device.h"
#include "status.h"
#include <errno.h>
#include <sys/stat.h>
#include <sys/unistd.h>

extern char _end asm("_end");
extern char _estack asm("_estack");

void *_sbrk(ptrdiff_t incr)
{
	static char *heap_end = NULL;
	char	    *prev;

	if (heap_end == NULL)
	{
		heap_end = &_end;
	}
	prev = heap_end;
	if ((heap_end + incr) > &_estack)
	{
		errno = ENOMEM;
		return (void *)-1;
	}
	heap_end += incr;
	return prev;
}

int _close(int file)
{
	(void)file;
	errno = ENOSYS;
	return -1;
}

int _fstat(int file, struct stat *st)
{
	(void)file;
	st->st_mode = S_IFCHR;
	return 0;
}

int _isatty(int file)
{
	(void)file;
	return 1;
}

int _lseek(int file, int ptr, int dir)
{
	(void)file;
	(void)ptr;
	(void)dir;
	return 0;
}

int _read(int file, char *ptr, int len)
{
	(void)file;
	(void)ptr;
	(void)len;
	return 0;
}

static struct device *s_console_dev;

static struct device *console_dev_get(void)
{
	if (s_console_dev != NULL)
	{
		return s_console_dev;
	}

	struct device *pdev = device_find_by_label("console");
	if (IS_ERR(pdev))
	{
		return NULL;
	}
	if (device_open(pdev, 0U) != MINI_OK)
	{
		return NULL;
	}
	s_console_dev = pdev;
	return s_console_dev;
}

int _write(int file, const char *ptr, int len)
{
	(void)file;
	if (len <= 0)
	{
		return len;
	}

	struct device *dev = console_dev_get();
	if (dev == NULL)
	{
		return len;
	}

	const char *seg = ptr;
	for (int i = 0; i < len; i++)
	{
		if (ptr[i] != '\n')
		{
			continue;
		}
		if (i > (int)(seg - ptr))
		{
			(void)device_write(dev, seg, (size_t)(ptr + i - seg), 0);
		}
		(void)device_write(dev, "\r\n", 2, 0);
		seg = ptr + i + 1;
	}
	if (seg < (ptr + len))
	{
		(void)device_write(dev, seg, (size_t)(ptr + len - seg), 0);
	}
	return len;
}

int _getpid(void)
{
	return 1;
}

void _kill(int pid, int sig)
{
	(void)pid;
	(void)sig;
}

__attribute__((noreturn)) void _exit(int code)
{
	(void)code;
	for (;;)
	{
	}
}
