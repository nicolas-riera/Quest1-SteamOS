// Unit test of quest1_names.h: each name once, in the order they came.
// Build: gcc -std=gnu11 -O2 test_names.c -o test_names
#include "quest1_names.h"

#include <stdio.h>

int main(void)
{
	const char *asked[] = {"VK_KHR_surface", "VK_KHR_external_memory_capabilities", "VK_KHR_surface", "VK_KHR_surface_x",
	                       "VK_KHR_external_memory_capabilities"};
	const char *names[5];
	char other[] = "VK_KHR_surface"; // the same name at another address
	uint32_t n = 0, twice = 0;
	for (int i = 0; i < 5; i++)
		twice += !q1_name_add(names, &n, asked[i]);
	twice += !q1_name_add(names, &n, other);
	if (n != 3 || twice != 3 || names[0] != asked[0] || names[1] != asked[1] || names[2] != asked[3]) {
		fprintf(stderr, "%u names, %u given twice\n", n, twice);
		return 1;
	}
	puts("ok");
	return 0;
}
