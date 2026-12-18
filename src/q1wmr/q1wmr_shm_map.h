// The reader's side of q1wmrd's shared memory (driver_quest1's wmr.cpp, the tests).
//
// q1wmrd unlinks and recreates its file at every start (an older layout's size or mode must not carry over). A reader
// that keeps its mapping then reads the old file, which nobody writes any more: on 2026-12-18 a restart of q1wmrd made
// the WMR controllers vanish from SteamVR until SteamVR was restarted. So the reader remembers which file it mapped
// (device and inode) and checks, while nothing in it is live, whether the path now names another one.
#pragma once

#include "q1wmr_shm.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace q1wmr {

class ShmMap
{
public:
	~ShmMap() { Close(); }

	//! Maps the file at path if it has the current magic and version.
	bool Open(const char *path)
	{
		Close();
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			return false;
		struct stat st;
		void *mm = fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(q1wmr_shm)
		               ? mmap(nullptr, sizeof(q1wmr_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
		               : MAP_FAILED;
		close(fd);
		if (mm == MAP_FAILED)
			return false;
		q1wmr_shm *s = (q1wmr_shm *)mm;
		if (s->magic != Q1WMR_SHM_MAGIC || s->version != Q1WMR_SHM_VERSION) {
			munmap(mm, sizeof(q1wmr_shm));
			return false;
		}
		shm_ = s;
		dev_ = st.st_dev;
		ino_ = st.st_ino;
		return true;
	}

	//! True when path no longer names the mapped file (q1wmrd restarted) or names none.
	bool Replaced(const char *path) const
	{
		struct stat st;
		return shm_ && (stat(path, &st) != 0 || st.st_dev != dev_ || st.st_ino != ino_);
	}

	void Close()
	{
		if (shm_)
			munmap((void *)shm_, sizeof(q1wmr_shm));
		shm_ = nullptr;
	}

	q1wmr_shm *Get() const { return shm_; }

private:
	q1wmr_shm *shm_ = nullptr;
	dev_t dev_ = 0;
	ino_t ino_ = 0;
};

} // namespace q1wmr
