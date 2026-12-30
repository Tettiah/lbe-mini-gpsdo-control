/* glibc 2.41 marks these __wur (warn_unused_result) when _FORTIFY_SOURCE is on, as in a Debian build; MSYS2 does not */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#define W __attribute__((warn_unused_result))
extern ssize_t read(int, void *, size_t) W;
extern ssize_t write(int, const void *, size_t) W;
extern int pipe(int[2]) W;
extern int pipe2(int[2], int) W;
extern int chdir(const char *) W;
extern int dup(int) W;
extern int ftruncate(int, off_t) W;
extern int truncate(const char *, off_t) W;
extern int symlink(const char *, const char *) W;
extern int link(const char *, const char *) W;
extern int chown(const char *, uid_t, gid_t) W;
extern int fchown(int, uid_t, gid_t) W;
extern ssize_t readlink(const char *, char *, size_t) W;
extern int system(const char *) W;
extern char *realpath(const char *, char *) W;
extern char *getcwd(char *, size_t) W;
extern size_t fread(void *, size_t, size_t, FILE *) W;
extern char *fgets(char *, int, FILE *) W;
extern FILE *freopen(const char *, const char *, FILE *) W;
extern int setuid(uid_t) W;
extern int setgid(gid_t) W;
#undef W
