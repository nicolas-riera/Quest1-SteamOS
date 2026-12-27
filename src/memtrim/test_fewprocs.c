// Unit test of quest1_fewprocs.h (tests/test_native.py): what is put behind Steam's arguments, and when nothing is.
#undef NDEBUG
#include "quest1_fewprocs.h"

#include <assert.h>

int main(void)
{
	char a0[] = "steamwebhelper", lang[] = "-lang=en_US", on[] = "--enable-features=A", old[] = "--disable-features=Old", off[] = "--disable-features=A,B";
	char *argv[] = {a0, lang, old, on, off, NULL};
	assert(fewprocs_arguments(5, argv) == 1);
	assert(argv[0] == a0 && argv[1] == lang && argv[2] == old && argv[3] == on && !argv[5]); // the last list counts
	assert(!strcmp(argv[4], "--disable-features=A,B,AudioServiceOutOfProcess"));
	const char *const once = argv[4];
	assert(fewprocs_arguments(5, argv) == 1 && argv[4] == once); // it is there

	char empty[] = "--disable-features=", other[] = "--disable-features=XAudioServiceOutOfProcess";
	char *second[] = {a0, empty, NULL}, *third[] = {a0, other, NULL};
	assert(fewprocs_arguments(2, second) == 1 && !strcmp(second[1], "--disable-features=AudioServiceOutOfProcess"));
	assert(fewprocs_arguments(2, third) == 1 && !strcmp(third[1], "--disable-features=XAudioServiceOutOfProcess,AudioServiceOutOfProcess"));

	char end[] = "--", late[] = "--disable-features=C"; // behind "--" nothing is an option
	char *none[] = {a0, lang, end, late, NULL}, *just[] = {a0, NULL};
	assert(fewprocs_arguments(4, none) == 0 && none[3] == late);
	assert(fewprocs_arguments(1, just) == 0 && fewprocs_arguments(0, just + 1) == 0);
	puts("ok");
	return 0;
}
