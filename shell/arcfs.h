/* Archives and disc images as folders, for wayhorn-explorer. Reading and extracting is done by 7-Zip (7zz / 7z / 7za), which opens
 * zip, 7z, rar, tar and its compressed forms, cab, iso, udf, img/ima (FAT), dmg, wim, squashfs, vhd and many more. */
#ifndef WAYHORN_ARCFS_H
#define WAYHORN_ARCFS_H
#include <stdbool.h>
#include <sys/types.h>
#include <time.h>

struct arc_ent { char *path; bool dir, enc; long long size; time_t mtime; };

struct arc {
	char file[4096];
	time_t fmtime; long long fsize;
	struct arc_ent *e; int n, cap;
	bool wrapped;        /* .tar.gz and friends: two 7-Zip runs, one for the compression and one for the tar */
	bool encrypted;      /* some member needs a password */
	char pass[128];
	long long total;     /* bytes of all the files */
	char err[400];
};

enum { ARC_OK = 0, ARC_NEED_PASSWORD = 1, ARC_ERROR = 2 };

bool arcfs_is_archive(const char *name);                 /* by extension */
bool arcfs_is_disc_image(const char *name);
const char *arcfs_type_label(const char *name);          /* "Compressed (zipped) Folder", "Disc Image File", "7z Archive" ... */
const char *arcfs_tool(void);                            /* the 7-Zip program, or NULL */
struct arc *arcfs_load(const char *file, const char *pass, int *status);
void arcfs_free(struct arc *a);

/* Extract `members` (full paths inside the archive; folders come with everything below them) or, with nm == 0, everything into `dest`.
 * Returns 0 on success. progress(pct, ud) is called now and then with 0..100 (when 7-Zip reports it); *cancel stops the run. */
int arcfs_extract(struct arc *a, const char *dest, char **members, int nm, volatile bool *cancel,
		void (*progress)(int pct, void *ud), void *ud, char *err, size_t errn);

#endif
