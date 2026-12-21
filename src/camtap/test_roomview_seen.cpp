// roomview::Seen (roomview_seen.h): the room view counts as shown only while the panels are lit or a stream runs, with
// the flag files Monado and the layer write, made here in a temporary folder.
#include "roomview_seen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static void touch(const std::string &p, time_t mtime)
{
	FILE *f = fopen(p.c_str(), "w");
	if (f)
		fclose(f);
	struct utimbuf t = {mtime, mtime};
	utime(p.c_str(), &t);
}

int main()
{
	char dir[] = "/tmp/q1seenXXXXXX";
	if (!mkdtemp(dir)) {
		printf("FAILED: mkdtemp\n");
		return 1;
	}
	const std::string off = std::string(dir) + "/panels-off", stream = std::string(dir) + "/streaming";
	const time_t now = time(nullptr);

	CHECK("worn: seen", roomview::Seen(off.c_str(), stream.c_str(), now));
	touch(off, now);
	CHECK("put down: not seen", !roomview::Seen(off.c_str(), stream.c_str(), now));
	touch(stream, now - 1);
	CHECK("put down, streaming: seen (the PC shows it)", roomview::Seen(off.c_str(), stream.c_str(), now));
	touch(stream, now - 10);
	CHECK("put down, a stream that ended: not seen", !roomview::Seen(off.c_str(), stream.c_str(), now));
	unlink(off.c_str());
	CHECK("worn again: seen", roomview::Seen(off.c_str(), stream.c_str(), now));

	unlink(stream.c_str());
	rmdir(dir);
	printf("%s\n", failed ? "FAILED" : "all passed");
	return failed != 0;
}
