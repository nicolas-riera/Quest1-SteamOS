"""src/vklayer-steamvr/quest1_compat_sync.c: a semaphore's sync file is asked of the driver once it has the submission."""
import subprocess
from pathlib import Path


def test_the_sync_file_waits_for_the_submission(root, build_native):
    """The layer's vkQueueSubmit returns before its worker gave the submission to the driver, which then has no sync file
    yet: vkGetSemaphoreFdKHR answered -1 to a Quest game's engine (headset, 2026-12-24)."""
    layer = Path(root) / "src/vklayer-steamvr"
    sync = (layer / "quest1_compat_sync.c").read_text(encoding="utf-8")
    code = sync[sync.index("static void wait_signal_submitted("):sync.index("// The blob returns VK_TIMEOUT at once for a fence")]
    exe = build_native("""
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>
typedef uint64_t VkSemaphore;
struct batch { struct { uint32_t signalSemaphoreCount; } info; VkSemaphore *signal_sems; };
struct submit_job { struct submit_job *next; struct batch *batches; uint32_t nbatches; };
struct device { pthread_mutex_t mutex; pthread_cond_t cond; struct submit_job *head; };
%s
static struct device d = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0};
static atomic_int given;
static void *worker(void *arg)
{
	for (struct submit_job *j = d.head; j; j = j->next) {
		usleep(20000); // (the driver's vkQueueSubmit)
		pthread_mutex_lock(&d.mutex);
		atomic_fetch_add(&given, 1);
		d.head = j->next;
		pthread_cond_broadcast(&d.cond);
		pthread_mutex_unlock(&d.mutex);
	}
	return arg;
}
int main(void)
{
	VkSemaphore a[] = {1, 2}, b[] = {3}, c[] = {4};
	struct batch one[] = {{{0}, 0}, {{2}, a}}, two[] = {{{1}, b}}, three[] = {{{1}, c}};
	struct submit_job j3 = {0, three, 1}, j2 = {&j3, two, 1}, j1 = {&j2, one, 2};
	wait_signal_submitted(&d, 3); // nothing queued
	d.head = &j1;
	wait_signal_submitted(&d, 9); // not one of theirs
	if (atomic_load(&given))
		return 1;
	pthread_t t;
	pthread_create(&t, 0, worker, 0);
	wait_signal_submitted(&d, 3);
	int n = atomic_load(&given);
	pthread_join(t, 0);
	return n >= 2 && n < 3 ? 0 : 2 + n;
}
""" % code, lang="c", flags=["-pthread"])
    assert subprocess.run([exe], timeout=10).returncode == 0
    get = (layer / "quest1_compat_timeline.c").read_text(encoding="utf-8")
    body = get[get.index("VKAPI_CALL GetSemaphoreFdKHR(VkDevice"):]
    assert body.index("wait_signal_submitted(") < body.index("d->GetSemaphoreFdKHR(device")
