// pilock: how long a real-time thread takes to give back a priority-inheriting mutex that normal threads want.
//
//   gcc -O2 -pthread -o pilock pilock.c && ./pilock [-c cpus] [seconds]        (as root, for SCHED_RR)
//
// The kernel's unlock looped with -EAGAIN while a waiter was on the futex's list but not yet on its rt_mutex's: a normal
// thread preempted between the two held up the real-time owner until it ran again (kernel/futex-pi-livelock.patch).
// 2026-12-22 on the headset: SteamVR's display thread spun 9 to 50 ms there. A long unlock is counted from 1 ms.
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t m;
static atomic_int stop;
static atomic_long taken;

static double us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

static void spin(double d)
{
	for (double e = us() + d; us() < e;)
		;
}

static void *normal(void *a)
{
	(void)a;
	while (!stop) {
		pthread_mutex_lock(&m);
		spin(20);
		pthread_mutex_unlock(&m);
		taken++;
		usleep(150);
	}
	return NULL;
}

static void *busy(void *a)
{
	(void)a;
	while (!stop)
		;
	return NULL;
}

int main(int argc, char **argv)
{
	int first = 4, last = 6, secs = 10;
	for (int o; (o = getopt(argc, argv, "c:")) != -1;)
		if (o != 'c' || sscanf(optarg, "%d-%d", &first, &last) != 2)
			return 2;
	if (optind < argc)
		secs = atoi(argv[optind]);
	cpu_set_t set;
	CPU_ZERO(&set);
	for (int i = first; i <= last; i++)
		CPU_SET(i, &set);
	if (sched_setaffinity(0, sizeof(set), &set))
		perror("affinity");
	pthread_mutexattr_t at;
	pthread_mutexattr_init(&at);
	pthread_mutexattr_setprotocol(&at, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&m, &at);
	pthread_t t[16];
	int n = 0;
	for (int i = 0; i < 4; i++)
		pthread_create(&t[n++], NULL, normal, NULL);
	for (int i = 0; i < 2 * (last - first + 1); i++)
		pthread_create(&t[n++], NULL, busy, NULL);
	struct sched_param sp = {.sched_priority = 40};
	int e = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
	if (e)
		printf("not real-time (%s): the numbers mean nothing\n", strerror(e));
	long rounds = 0, late = 0;
	double lock_max = 0, unlock_max = 0;
	for (double end = us() + secs * 1e6; us() < end; rounds++) {
		double a = us();
		pthread_mutex_lock(&m);
		double b = us();
		spin(30);
		double c = us();
		pthread_mutex_unlock(&m);
		double d = us();
		lock_max = b - a > lock_max ? b - a : lock_max;
		unlock_max = d - c > unlock_max ? d - c : unlock_max;
		late += d - c > 1000;
		usleep(300);
	}
	stop = 1;
	for (int i = 0; i < n; i++)
		pthread_join(t[i], NULL);
	printf("%ld rounds, unlock at most %.2f ms, %ld over 1 ms; lock at most %.2f ms; the others took it %ld times\n",
	       rounds, unlock_max / 1e3, late, lock_max / 1e3, (long)taken);
	return late != 0;
}
