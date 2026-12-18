// test_import_twin: q1_import_twin (quest1_import_twin.h), the check that keeps what the layer holds of a frame buffer
// while another import of it is alive. Files are modelled as numbers: imports a and b hold the same file when
// file[a] == file[b].
#include <stdio.h>

#include "quest1_import_twin.h"

static const int file[] = {7, 8, 7, 9, 8};
static bool alive[] = {false, true, true, true, false};

static bool live(const void *ctx, unsigned k)
{
	(void)ctx;
	return alive[k];
}
static bool same(const void *ctx, unsigned a, unsigned b)
{
	(void)ctx;
	return file[a] == file[b];
}

static int fails;
static void expect(const char *what, int got, int want)
{
	printf("%s %s: %d (want %d)\n", got == want ? "ok  " : "FAIL", what, got, want);
	fails += got != want;
}

int main(void)
{
	// 2026-12-18: vrlink's buffer imported again (2) before its older import (0) is freed
	expect("older import freed, a newer one of the same buffer lives", q1_import_twin(5, 0, NULL, live, same), 2);
	// the last import of a buffer: everything kept of it goes
	expect("last import of its buffer", q1_import_twin(5, 3, NULL, live, same), -1);
	// a twin that is gone too does not count
	expect("the other import of the buffer freed already", q1_import_twin(5, 1, NULL, live, same), -1);
	alive[2] = false;
	expect("then the newer one freed", q1_import_twin(5, 2, NULL, live, same), -1);
	return fails != 0;
}
