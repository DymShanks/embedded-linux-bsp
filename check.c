// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the guest ABI, including the exact errno on failed transactions. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void expect(const char *path, const char *input, const char *output, int err)
{
	char buf[64] = {};
	int fd = open(path, input ? O_WRONLY : O_RDONLY);
	ssize_t n;
	int saved;

	if (fd < 0) {
		perror(path);
		exit(1);
	}
	n = input ? write(fd, input, strlen(input)) : read(fd, buf, sizeof(buf) - 1);
	saved = n < 0 ? errno : 0;
	close(fd);
	if (saved != err || (!err && (input ? n != (ssize_t)strlen(input) :
					     strcmp(buf, output)))) {
		fprintf(stderr, "%s expected %s errno=%d, got '%s' errno=%d\n",
			path, input ? input : output, err, buf, saved);
		exit(1);
	}
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "off")) {
		expect(argv[2], NULL, "", ENODEV);
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "late")) {
		expect(argv[2], "late", NULL, ETIMEDOUT);
		/* A stale completion must not satisfy the next suppressed ping. */
		expect(argv[2], "0", NULL, ETIMEDOUT);
		return 0;
	}
	if (argc == 2) {
		expect(argv[1], "bad", NULL, EINVAL);
		expect(argv[1], "0", NULL, ETIMEDOUT);
		for (int i = 0; i < 32; i++)
			expect(argv[1], "1", NULL, 0);
		return 0;
	}
	if (argc != 3)
		return 2;
	expect(argv[2], NULL, "25000\n", 0);
	expect(argv[1], "32768", NULL, EINVAL);
	expect(argv[1], "-32769", NULL, EINVAL);
	expect(argv[2], NULL, "25000\n", 0);
	expect(argv[1], "-32768", NULL, 0);
	expect(argv[2], NULL, "", EIO);
	for (int value = -32767; value <= 32767; value += 257) {
		char raw[16], result[16];

		snprintf(raw, sizeof(raw), "%d", value);
		snprintf(result, sizeof(result), "%d\n", value * 250);
		expect(argv[1], raw, NULL, 0);
		expect(argv[2], NULL, result, 0);
	}
	expect(argv[1], "32767", NULL, 0);
	expect(argv[2], NULL, "8191750\n", 0);
	expect(argv[1], "0", NULL, 0);
	expect(argv[2], NULL, "0\n", 0);
	return 0;
}
