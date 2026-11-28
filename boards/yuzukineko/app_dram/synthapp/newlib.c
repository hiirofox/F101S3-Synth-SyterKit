/* SPDX-License-Identifier: GPL-2.0+ */

#include <stdlib.h>
#include <string.h>
#include <sys/errno.h>
#include <sys/reent.h>

extern int uart_putchar(int c);

/* Share SyterKit's initialized PSRAM heap with newlib's stdio internals. */
void *_malloc_r(struct _reent *reent, size_t size)
{
	void *ptr = malloc(size ? size : 1);

	if (!ptr)
		reent->_errno = ENOMEM;
	return ptr;
}

void *_calloc_r(struct _reent *reent, size_t count, size_t size)
{
	size_t bytes;
	void *ptr;

	if (__builtin_mul_overflow(count, size, &bytes)) {
		reent->_errno = ENOMEM;
		return NULL;
	}

	ptr = _malloc_r(reent, bytes);
	if (ptr)
		memset(ptr, 0, bytes);
	return ptr;
}

void *_realloc_r(struct _reent *reent, void *ptr, size_t size)
{
	void *result;

	if (!ptr)
		return _malloc_r(reent, size);

	result = realloc(ptr, size);
	if (!result && size)
		reent->_errno = ENOMEM;
	return result;
}

void _free_r(struct _reent *reent, void *ptr)
{
	(void)reent;
	free(ptr);
}

int _write(int fd, const void *buffer, size_t length)
{
	const unsigned char *bytes = buffer;

	if (fd != 1 && fd != 2) {
		errno = EBADF;
		return -1;
	}

	for (size_t i = 0; i < length; ++i)
		uart_putchar(bytes[i]);
	return length;
}
