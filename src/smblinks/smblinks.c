// libquest1_smblinks.so, preloaded into the smbd of `quest1-pc share` (docs/pc-access.md).
//
// 1. A folder that holds symbolic links can be deleted from the PC, and only the links go.
//
// SMB clients see through links: with Samba following them, deleting a folder in Windows' Explorer deletes what its links point to
// (seen 2026-12-23), and every Proton prefix has a link to /. So the share does not follow them, which hides them, and then Samba
// refuses to delete a folder with "something" left in it. Its "delete veto files" takes hidden things away with their folder, but
// among links only the ones that point nowhere (source3/smbd/dir.c, can_delete_directory_hnd: a fstatat that follows). Here every
// link points nowhere to a fstatat that follows.
//
// 2. The disk is not a read-only one. Its root is (quest1-pc's assemble: nothing can be put beside the folders), statvfs says so, and
// Samba tells Windows that of the whole disk (FILE_READ_ONLY_VOLUME). The Explorer then takes Cut, Rename and Delete out of its menu
// everywhere on it, though each of them works (the owner, 2026-12-24). What cannot be written still answers so when it is tried.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#define PUBLIC __attribute__((visibility("default")))

PUBLIC int fstatat(int dir, const char *path, struct stat *st, int flags)
{
	static int (*real)(int, const char *, struct stat *, int);

	if (!real)
		real = (int (*)(int, const char *, struct stat *, int))dlsym(RTLD_NEXT, "fstatat");
	int r = real(dir, path, st, flags | AT_SYMLINK_NOFOLLOW);
	if (r == 0 && !(flags & AT_SYMLINK_NOFOLLOW) && S_ISLNK(st->st_mode)) {
		errno = ELOOP;
		return -1;
	}
	return r;
}

// the name it has for a program built with 64-bit file offsets; the same structure on a 64-bit system
PUBLIC int fstatat64(int dir, const char *path, struct stat64 *st, int flags)
{
	return fstatat(dir, path, (struct stat *)st, flags);
}

PUBLIC int statvfs(const char *path, struct statvfs *st)
{
	static int (*real)(const char *, struct statvfs *);

	if (!real)
		real = (int (*)(const char *, struct statvfs *))dlsym(RTLD_NEXT, "statvfs");
	const int r = real(path, st);
	if (r == 0)
		st->f_flag &= ~(unsigned long)ST_RDONLY;
	return r;
}

PUBLIC int statvfs64(const char *path, struct statvfs64 *st)
{
	return statvfs(path, (struct statvfs *)st);
}
